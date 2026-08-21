#include "common.h"

static int receive_file(socket_t sock, const char *outdir) {
    char *buf = malloc(BUF_SIZE);
    if (!buf) {
        perror("malloc");
        CLOSESOCK(sock);
        return -1;
    }

    set_fast_options(sock);

    uint32_t name_len_net = 0;
    if (recv_all(sock, (char *)&name_len_net, 4) != 0) {
        free(buf);
        CLOSESOCK(sock);
        fprintf(stderr, "Connection closed before file metadata was received\n");
        return -1;
    }
    uint32_t name_len = ntohl(name_len_net);

    char filename[1024];
    if (name_len == 0 || name_len >= sizeof(filename)) {
        free(buf);
        CLOSESOCK(sock);
        fprintf(stderr, "Invalid filename received from server\n");
        return -1;
    }

    if (recv_all(sock, filename, name_len) != 0) {
        free(buf);
        CLOSESOCK(sock);
        fprintf(stderr, "Connection closed while receiving filename\n");
        return -1;
    }
    filename[name_len] = '\0';

    uint64_t filesize_net = 0;
    if (recv_all(sock, (char *)&filesize_net, 8) != 0) {
        free(buf);
        CLOSESOCK(sock);
        fprintf(stderr, "Connection closed while receiving file size\n");
        return -1;
    }
    uint64_t filesize = swap64_net(filesize_net);

    char outpath[2048];
    snprintf(outpath, sizeof(outpath), "%s/%s", outdir, filename);

    FILE *f = fopen(outpath, "wb");
    if (!f) {
        perror("fopen");
        free(buf);
        CLOSESOCK(sock);
        return -1;
    }

    uint64_t remaining = filesize;
    uint64_t start_ms = now_ms();
    uint64_t last_status_ms = start_ms;
    printf("Receiving '%s' (%llu bytes)\n", filename, (unsigned long long)filesize);
    fflush(stdout);

    while (remaining > 0) {
        size_t chunk = remaining < (uint64_t)BUF_SIZE ? (size_t)remaining : (size_t)BUF_SIZE;
        int n = recv(sock, buf, (int)chunk, 0);
        if (n <= 0) {
            fprintf(stderr, "Connection closed after %llu of %llu bytes\n",
                    (unsigned long long)(filesize - remaining),
                    (unsigned long long)filesize);
            fclose(f);
            free(buf);
            CLOSESOCK(sock);
            return -1;
        }
        if (fwrite(buf, 1, (size_t)n, f) != (size_t)n) {
            perror("fwrite");
            fclose(f);
            free(buf);
            CLOSESOCK(sock);
            return -1;
        }
        remaining -= (uint64_t)n;
        uint64_t current_ms = now_ms();
        if (current_ms - last_status_ms >= 500 || remaining == 0) {
            print_transfer_status("Receiving", filename, filesize - remaining, filesize, start_ms);
            last_status_ms = current_ms;
        }
    }

    if (fclose(f) != 0) {
        perror("fclose");
        free(buf);
        CLOSESOCK(sock);
        return -1;
    }

    double elapsed = (double)(now_ms() - start_ms) / 1000.0;
    if (elapsed <= 0.0) elapsed = 0.001;
    double mb = (double)filesize / (1024.0 * 1024.0);
    printf("\nReceived '%s' (%.2f MB) in %.2fs (%.2f MB/s)\n",
           filename, mb, elapsed, mb / elapsed);
    fflush(stdout);

    free(buf);
    CLOSESOCK(sock);
    return 0;
}

int main(int argc, char *argv[]) {
    if (argc < 2) {
        fprintf(stderr, "Usage: %s <server_ip> [port] [output_dir]\n", argv[0]);
        return 1;
    }

    const char *server_ip = argv[1];
    int port = PORT;
    if (argc >= 3) {
        port = atoi(argv[2]);
        if (port <= 0 || port > 65535) {
            fprintf(stderr, "Invalid port: %s\n", argv[2]);
            return 1;
        }
    }

    const char *outdir = argc >= 4 ? argv[3] : ".";
    ensure_directory(outdir);
    INIT_SOCKETS();
    init_output_lock();

    socket_t sock = socket(AF_INET, SOCK_STREAM, 0);
    if (sock == SOCK_ERR) die("socket");

    set_fast_options(sock);

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons((unsigned short)port);
    if (inet_pton(AF_INET, server_ip, &addr.sin_addr) != 1) {
        fprintf(stderr, "Invalid server IP: %s\n", server_ip);
        CLOSESOCK(sock);
        CLEANUP_SOCKETS();
        return 1;
    }

    if (connect(sock, (struct sockaddr *)&addr, sizeof(addr)) == SOCK_ERR) {
        perror("connect");
        CLOSESOCK(sock);
        CLEANUP_SOCKETS();
        return 1;
    }

    printf("Connected to %s:%d, downloading file...\n", server_ip, port);
    fflush(stdout);

    int result = receive_file(sock, outdir);
    CLOSESOCK(sock);
    CLEANUP_SOCKETS();
    cleanup_output_lock();
    return result == 0 ? 0 : 1;
}
