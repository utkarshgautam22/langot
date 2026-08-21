#include "common.h"

typedef struct {
    socket_t client;
    char filepath[4096];
    char ip[64];
} ClientSession;

/* Wire protocol per transfer:
   [4 bytes name_len (net order)]
   [name_len bytes filename]
   [8 bytes filesize  (net order)]
   [filesize bytes raw file data]
*/

static void send_file_to_client(socket_t client, const char *filepath) {
    FILE *f = fopen(filepath, "rb");
    if (!f) {
        OUTPUT_LOCK();
        fprintf(stderr, "Failed to open file: %s\n", filepath);
        OUTPUT_UNLOCK();
        return;
    }

    if (
    #ifdef _WIN32
        _fseeki64(f, 0, SEEK_END)
    #else
        fseeko(f, 0, SEEK_END)
    #endif
        != 0) {
        OUTPUT_LOCK();
        fprintf(stderr, "fseek(END) failed for %s\n", filepath);
        OUTPUT_UNLOCK();
        fclose(f);
        return;
    }
    int64_t filesize =
    #ifdef _WIN32
        _ftelli64(f);
    #else
        ftello(f);
    #endif
    if (filesize < 0) {
        OUTPUT_LOCK();
        fprintf(stderr, "ftell failed for %s\n", filepath);
        OUTPUT_UNLOCK();
        fclose(f);
        return;
    }
    if (
    #ifdef _WIN32
        _fseeki64(f, 0, SEEK_SET)
    #else
        fseeko(f, 0, SEEK_SET)
    #endif
        != 0) {
        OUTPUT_LOCK();
        fprintf(stderr, "fseek(SET) failed for %s\n", filepath);
        OUTPUT_UNLOCK();
        fclose(f);
        return;
    }

    const char *filename = filepath;
    const char *slash1 = strrchr(filepath, '/');
    const char *slash2 = strrchr(filepath, '\\');
    const char *slash = (slash1 > slash2) ? slash1 : slash2;
    if (slash) filename = slash + 1;

    uint32_t name_len = (uint32_t)strlen(filename);
    uint32_t name_len_net = htonl(name_len);
    if (send_all(client, (char *)&name_len_net, 4) != 0) {
        fclose(f);
        return;
    }
    if (send_all(client, filename, name_len) != 0) {
        fclose(f);
        return;
    }

    uint64_t filesize_net = swap64_net((uint64_t)filesize);
    if (send_all(client, (char *)&filesize_net, 8) != 0) {
        fclose(f);
        return;
    }

    char *buf = malloc(BUF_SIZE);
    if (!buf) {
        OUTPUT_LOCK();
        fprintf(stderr, "malloc failed while sending %s\n", filepath);
        OUTPUT_UNLOCK();
        fclose(f);
        return;
    }

    size_t n;
    uint64_t start_ms = now_ms();
    uint64_t last_status_ms = start_ms;
    uint64_t sent_total = 0;
    OUTPUT_LOCK();
    printf("Sending '%s' (%llu bytes) to %s\n", filename, (unsigned long long)filesize, filepath);
    fflush(stdout);
    OUTPUT_UNLOCK();

    while ((n = fread(buf, 1, BUF_SIZE, f)) > 0) {
        if (send_all(client, buf, n) != 0) {
            OUTPUT_LOCK();
            fprintf(stderr, "send failed after %llu bytes for %s\n", (unsigned long long)sent_total, filepath);
            OUTPUT_UNLOCK();
            break;
        }
        sent_total += n;
        uint64_t current_ms = now_ms();
        if (current_ms - last_status_ms >= 500 || sent_total == (uint64_t)filesize) {
            print_transfer_status("Sending", filename, sent_total, (uint64_t)filesize, start_ms);
            last_status_ms = current_ms;
        }
    }

    double elapsed = (double)(now_ms() - start_ms) / 1000.0;
    if (elapsed <= 0.0) elapsed = 0.001;
    double mb = (double)sent_total / (1024.0 * 1024.0);
    OUTPUT_LOCK();
    printf("\nSent '%s' (%.2f MB) in %.2fs (%.2f MB/s)\n",
           filename, mb, elapsed, mb / elapsed);
    fflush(stdout);
    OUTPUT_UNLOCK();

    free(buf);
    fclose(f);
}

static void *handle_client_thread(void *arg) {
    ClientSession *session = (ClientSession *)arg;
    if (!session) return NULL;

    OUTPUT_LOCK();
    printf("Client connected from %s\n", session->ip);
    fflush(stdout);
    OUTPUT_UNLOCK();

    set_fast_options(session->client);
    send_file_to_client(session->client, session->filepath);
    CLOSESOCK(session->client);
    free(session);
    return NULL;
}

#ifdef _WIN32
static unsigned __stdcall handle_client_thread_win(void *arg) {
    handle_client_thread(arg);
    return 0;
}
#endif

int main(int argc, char *argv[]) {
    if (argc < 2) {
        fprintf(stderr, "Usage: %s <file_path> [port]\n", argv[0]);
        return 1;
    }

    const char *filepath = argv[1];
    FILE *source = fopen(filepath, "rb");
    if (!source) {
        fprintf(stderr, "Cannot open source file: %s\n", filepath);
        return 1;
    }
    fclose(source);

    int port = PORT;
    if (argc >= 3) {
        port = atoi(argv[2]);
        if (port <= 0 || port > 65535) {
            fprintf(stderr, "Invalid port: %s\n", argv[2]);
            return 1;
        }
    }

    init_output_lock();

    INIT_SOCKETS();

    socket_t listener = socket(AF_INET, SOCK_STREAM, 0);
    if (listener == SOCK_ERR) die("socket");

    int opt = 1;
    setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, (const char *)&opt, sizeof(opt));
    set_fast_options(listener);

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons((unsigned short)port);

    if (bind(listener, (struct sockaddr *)&addr, sizeof(addr)) == SOCK_ERR) die("bind");
    if (listen(listener, SOMAXCONN) == SOCK_ERR) die("listen");

    printf("Listening on port %d for incoming clients...\n", port);
    fflush(stdout);

    while (1) {
        struct sockaddr_in client_addr;
        socklen_t addrlen = sizeof(client_addr);
        socket_t client = accept(listener, (struct sockaddr *)&client_addr, &addrlen);
        if (client == SOCK_ERR) {
            continue;
        }

        ClientSession *session = calloc(1, sizeof(*session));
        if (!session) {
            fprintf(stderr, "Failed to allocate session\n");
            CLOSESOCK(client);
            continue;
        }

        session->client = client;
        snprintf(session->filepath, sizeof(session->filepath), "%s", filepath);
        inet_ntop(AF_INET, &client_addr.sin_addr, session->ip, sizeof(session->ip));

        thread_t worker;
        if (start_thread(&worker,
    #ifdef _WIN32
            handle_client_thread_win,
    #else
            handle_client_thread,
    #endif
            session) != 0) {
            OUTPUT_LOCK();
            fprintf(stderr, "Failed to start worker thread for %s\n", session->ip);
            OUTPUT_UNLOCK();
            CLOSESOCK(session->client);
            free(session);
            continue;
        }

        detach_thread(worker);
    }

    CLOSESOCK(listener);
    CLEANUP_SOCKETS();
    cleanup_output_lock();
    return 0;
}
