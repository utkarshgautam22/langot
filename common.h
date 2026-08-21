#ifndef COMMON_H
#define COMMON_H

#ifdef _WIN32
    #ifndef _WIN32_WINNT
        #define _WIN32_WINNT 0x0601
    #endif
    #include <winsock2.h>
    #include <ws2tcpip.h>
    #include <windows.h>
    #include <direct.h>
    #include <process.h>
    #pragma comment(lib, "ws2_32.lib")
    typedef SOCKET socket_t;
    typedef HANDLE thread_t;
    #define CLOSESOCK closesocket
    #define SOCK_ERR INVALID_SOCKET
    #define INIT_SOCKETS() do { WSADATA wsa; WSAStartup(MAKEWORD(2,2), &wsa); } while (0)
    #define CLEANUP_SOCKETS() WSACleanup()
    static int start_thread(thread_t *handle, unsigned (__stdcall *func)(void *), void *arg) {
        unsigned thread_id = 0;
        *handle = (thread_t)_beginthreadex(NULL, 0, func, arg, 0, &thread_id);
        return *handle == 0 ? -1 : 0;
    }
    static void detach_thread(thread_t handle) {
        CloseHandle(handle);
    }
#else
    #include <pthread.h>
    #include <sys/socket.h>
    #include <netinet/in.h>
    #include <netinet/tcp.h>
    #include <arpa/inet.h>
    #include <unistd.h>
    #include <sys/time.h>
    #include <errno.h>
    typedef int socket_t;
    typedef pthread_t thread_t;
    #define CLOSESOCK close
    #define SOCK_ERR -1
    #define INIT_SOCKETS() do {} while (0)
    #define CLEANUP_SOCKETS() do {} while (0)
    static int start_thread(thread_t *handle, void *(*func)(void *), void *arg) {
        return pthread_create(handle, NULL, func, arg);
    }
    static void detach_thread(thread_t handle) {
        pthread_detach(handle);
    }
#endif

static void init_output_lock(void);
static void cleanup_output_lock(void);

#ifdef _WIN32
    static CRITICAL_SECTION g_output_lock;
    static void init_output_lock(void) { InitializeCriticalSection(&g_output_lock); }
    static void cleanup_output_lock(void) { DeleteCriticalSection(&g_output_lock); }
    #define OUTPUT_LOCK() EnterCriticalSection(&g_output_lock)
    #define OUTPUT_UNLOCK() LeaveCriticalSection(&g_output_lock)
#else
    static pthread_mutex_t g_output_lock = PTHREAD_MUTEX_INITIALIZER;
    static void init_output_lock(void) { (void)0; }
    static void cleanup_output_lock(void) { (void)0; }
    #define OUTPUT_LOCK() pthread_mutex_lock(&g_output_lock)
    #define OUTPUT_UNLOCK() pthread_mutex_unlock(&g_output_lock)
#endif

#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>

#define BUF_SIZE (8 * 1024 * 1024)   /* 8 MB streaming chunks for large files */
#define PORT 5001

static void die(const char *msg) {
    perror(msg);
    exit(1);
}

static uint64_t now_ms(void) {
#ifdef _WIN32
    return GetTickCount64();
#else
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (uint64_t)tv.tv_sec * 1000ULL + (uint64_t)tv.tv_usec / 1000ULL;
#endif
}

static void print_transfer_status(const char *verb, const char *filename,
    uint64_t transferred, uint64_t total, uint64_t start_ms) {
    double elapsed = (double)(now_ms() - start_ms) / 1000.0;
    if (elapsed <= 0.001) elapsed = 0.001;

    double done_mb = (double)transferred / (1024.0 * 1024.0);
    double total_mb = total > 0 ? (double)total / (1024.0 * 1024.0) : done_mb;
    double pct = total > 0 ? (double)transferred / (double)total * 100.0 : 100.0;
    double speed_mb = transferred > 0 ? (double)transferred / elapsed / (1024.0 * 1024.0) : 0.0;
    double remaining_mb = total > transferred ? (double)(total - transferred) / (1024.0 * 1024.0) : 0.0;
    double eta_seconds = speed_mb > 0.0 ? remaining_mb / speed_mb : 0.0;
    unsigned int eta_sec = (unsigned int)eta_seconds;
    unsigned int hours = eta_sec / 3600;
    unsigned int minutes = (eta_sec % 3600) / 60;
    unsigned int seconds = eta_sec % 60;

    OUTPUT_LOCK();
    printf("%s '%s' %.1f%% (%0.2f/%0.2f MB) @ %.2f MB/s ETA %02u:%02u:%02u\r",
           verb, filename, pct, done_mb, total_mb, speed_mb, hours, minutes, seconds);
    fflush(stdout);
    OUTPUT_UNLOCK();
}

static uint64_t swap64_net(uint64_t val) {
    uint32_t hi = htonl((uint32_t)(val >> 32));
    uint32_t lo = htonl((uint32_t)(val & 0xFFFFFFFFu));
    return ((uint64_t)lo << 32) | hi;
}

static int send_all(socket_t sock, const char *buf, size_t len) {
    size_t sent = 0;
    while (sent < len) {
        int n = send(sock, buf + sent, (int)(len - sent), 0);
        if (n <= 0) return -1;
        sent += (size_t)n;
    }
    return 0;
}

static int recv_all(socket_t sock, char *buf, size_t len) {
    size_t got = 0;
    while (got < len) {
        int n = recv(sock, buf + got, (int)(len - got), 0);
        if (n <= 0) return -1;
        got += (size_t)n;
    }
    return 0;
}

static void ensure_directory(const char *path) {
    char tmp[4096];
    size_t len = strlen(path);
    if (len == 0 || len >= sizeof(tmp)) return;

    memcpy(tmp, path, len + 1);
    for (char *p = tmp + 1; *p; ++p) {
        if (*p == '/' || *p == '\\') {
            *p = '\0';
#ifdef _WIN32
            _mkdir(tmp);
#else
            mkdir(tmp, 0777);
#endif
            *p = '/';
        }
    }

#ifdef _WIN32
    _mkdir(tmp);
#else
    mkdir(tmp, 0777);
#endif
}

static void set_fast_options(socket_t sock) {
    int keepalive = 1;
    setsockopt(sock, SOL_SOCKET, SO_KEEPALIVE, (const char *)&keepalive, sizeof(keepalive));

    int bufsize = 16 * 1024 * 1024; /* 16 MB socket windows for high-bandwidth links */
    setsockopt(sock, SOL_SOCKET, SO_SNDBUF, (const char *)&bufsize, sizeof(bufsize));
    setsockopt(sock, SOL_SOCKET, SO_RCVBUF, (const char *)&bufsize, sizeof(bufsize));
}

#endif