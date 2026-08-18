#define _POSIX_C_SOURCE 200809L

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#define DEFAULT_PORT 8080
#define DEFAULT_ROOT "www"
#define BACKLOG 16
#define REQUEST_SIZE 8192
#define IO_BUFFER_SIZE 16384

static volatile sig_atomic_t running = 1;
static int server_fd = -1;

static void stop_server(int signal_number) {
    (void)signal_number;
    running = 0;
    if (server_fd >= 0) {
        close(server_fd);
        server_fd = -1;
    }
}

static bool send_all(int fd, const void *data, size_t length) {
    const char *cursor = data;
    while (length > 0) {
        ssize_t sent = send(fd, cursor, length, 0);
        if (sent < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (sent == 0) return false;
        cursor += sent;
        length -= (size_t)sent;
    }
    return true;
}

static const char *mime_type(const char *path) {
    const char *extension = strrchr(path, '.');
    if (!extension) return "application/octet-stream";
    if (!strcasecmp(extension, ".html") || !strcasecmp(extension, ".htm")) return "text/html; charset=utf-8";
    if (!strcasecmp(extension, ".css")) return "text/css; charset=utf-8";
    if (!strcasecmp(extension, ".js")) return "application/javascript; charset=utf-8";
    if (!strcasecmp(extension, ".json")) return "application/json; charset=utf-8";
    if (!strcasecmp(extension, ".txt")) return "text/plain; charset=utf-8";
    if (!strcasecmp(extension, ".png")) return "image/png";
    if (!strcasecmp(extension, ".jpg") || !strcasecmp(extension, ".jpeg")) return "image/jpeg";
    if (!strcasecmp(extension, ".gif")) return "image/gif";
    if (!strcasecmp(extension, ".svg")) return "image/svg+xml";
    if (!strcasecmp(extension, ".ico")) return "image/x-icon";
    return "application/octet-stream";
}

static void send_error(int client_fd, int status, const char *reason,
                       const char *message, bool include_body) {
    char body[1024];
    int body_length = snprintf(body, sizeof(body),
        "<!doctype html><html><head><meta charset=\"utf-8\"><title>%d %s</title></head>"
        "<body><h1>%d %s</h1><p>%s</p></body></html>\n",
        status, reason, status, reason, message);
    if (body_length < 0) return;

    char header[1024];
    int header_length = snprintf(header, sizeof(header),
        "HTTP/1.1 %d %s\r\n"
        "Content-Type: text/html; charset=utf-8\r\n"
        "Content-Length: %d\r\n"
        "Connection: close\r\n"
        "X-Content-Type-Options: nosniff\r\n\r\n",
        status, reason, body_length);
    if (header_length > 0) send_all(client_fd, header, (size_t)header_length);
    if (include_body) send_all(client_fd, body, (size_t)body_length);
}

static bool safe_url_path(const char *path) {
    if (path[0] != '/') return false;
    const char *segment = path;
    while ((segment = strstr(segment, "..")) != NULL) {
        bool starts_segment = segment == path || segment[-1] == '/';
        bool ends_segment = segment[2] == '\0' || segment[2] == '/' || segment[2] == '?';
        if (starts_segment && ends_segment) return false;
        segment += 2;
    }
    return strchr(path, '\\') == NULL;
}

static void serve_file(int client_fd, const char *root, const char *url_path,
                       bool include_body) {
    char clean_path[REQUEST_SIZE];
    snprintf(clean_path, sizeof(clean_path), "%s", url_path);
    char *query = strchr(clean_path, '?');
    if (query) *query = '\0';

    if (!safe_url_path(clean_path)) {
        send_error(client_fd, 403, "Forbidden", "The requested path is not allowed.", include_body);
        return;
    }

    char file_path[REQUEST_SIZE * 2];
    const char *relative = clean_path + 1;
    if (*relative == '\0') relative = "index.html";
    int path_length = snprintf(file_path, sizeof(file_path), "%s/%s", root, relative);
    if (path_length < 0 || (size_t)path_length >= sizeof(file_path)) {
        send_error(client_fd, 414, "URI Too Long", "The requested URI is too long.", include_body);
        return;
    }

    struct stat details;
    if (stat(file_path, &details) == 0 && S_ISDIR(details.st_mode)) {
        size_t used = strlen(file_path);
        if (used + sizeof("/index.html") > sizeof(file_path)) {
            send_error(client_fd, 414, "URI Too Long", "The requested URI is too long.", include_body);
            return;
        }
        memcpy(file_path + used, "/index.html", sizeof("/index.html"));
    }

    FILE *file = fopen(file_path, "rb");
    if (!file || stat(file_path, &details) != 0 || !S_ISREG(details.st_mode)) {
        if (file) fclose(file);
        send_error(client_fd, 404, "Not Found", "The requested resource could not be found.", include_body);
        return;
    }

    char header[1024];
    int header_length = snprintf(header, sizeof(header),
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: %s\r\n"
        "Content-Length: %lld\r\n"
        "Connection: close\r\n"
        "X-Content-Type-Options: nosniff\r\n\r\n",
        mime_type(file_path), (long long)details.st_size);

    if (header_length > 0 && send_all(client_fd, header, (size_t)header_length) && include_body) {
        char buffer[IO_BUFFER_SIZE];
        size_t count;
        while ((count = fread(buffer, 1, sizeof(buffer), file)) > 0) {
            if (!send_all(client_fd, buffer, count)) break;
        }
    }
    fclose(file);
}

static void handle_client(int client_fd, const char *root) {
    char request[REQUEST_SIZE + 1];
    size_t used = 0;

    while (used < REQUEST_SIZE) {
        ssize_t received = recv(client_fd, request + used, REQUEST_SIZE - used, 0);
        if (received < 0) {
            if (errno == EINTR) continue;
            return;
        }
        if (received == 0) break;
        used += (size_t)received;
        request[used] = '\0';
        if (strstr(request, "\r\n\r\n")) break;
    }

    if (used == REQUEST_SIZE && !strstr(request, "\r\n\r\n")) {
        send_error(client_fd, 431, "Request Header Fields Too Large", "Request headers are too large.", true);
        return;
    }

    char method[16], target[REQUEST_SIZE], version[16];
    if (sscanf(request, "%15s %8191s %15s", method, target, version) != 3 ||
        (strcmp(version, "HTTP/1.0") && strcmp(version, "HTTP/1.1"))) {
        send_error(client_fd, 400, "Bad Request", "The HTTP request is malformed.", true);
        return;
    }

    bool is_head = !strcmp(method, "HEAD");
    if (strcmp(method, "GET") && !is_head) {
        const char response[] =
            "HTTP/1.1 405 Method Not Allowed\r\nAllow: GET, HEAD\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
        send_all(client_fd, response, sizeof(response) - 1);
        return;
    }

    printf("%s %s\n", method, target);
    serve_file(client_fd, root, target, !is_head);
}

static int parse_port(const char *text) {
    char *end = NULL;
    errno = 0;
    long value = strtol(text, &end, 10);
    if (errno || !end || *end != '\0' || value < 1 || value > 65535) return -1;
    return (int)value;
}

int main(int argc, char **argv) {
    int port = DEFAULT_PORT;
    const char *root = DEFAULT_ROOT;
    if (argc > 1) port = parse_port(argv[1]);
    if (argc > 2) root = argv[2];
    if (argc > 3 || port < 0) {
        fprintf(stderr, "Usage: %s [port] [document-root]\n", argv[0]);
        return EXIT_FAILURE;
    }

    struct stat root_details;
    if (stat(root, &root_details) != 0 || !S_ISDIR(root_details.st_mode)) {
        fprintf(stderr, "Document root '%s' is not a readable directory.\n", root);
        return EXIT_FAILURE;
    }

    signal(SIGINT, stop_server);
    signal(SIGTERM, stop_server);
    signal(SIGPIPE, SIG_IGN);

    server_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (server_fd < 0) { perror("socket"); return EXIT_FAILURE; }

    int enabled = 1;
    if (setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, &enabled, sizeof(enabled)) < 0) {
        perror("setsockopt"); close(server_fd); return EXIT_FAILURE;
    }

    struct sockaddr_in address = {0};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_ANY);
    address.sin_port = htons((uint16_t)port);

    if (bind(server_fd, (struct sockaddr *)&address, sizeof(address)) < 0) {
        perror("bind"); close(server_fd); return EXIT_FAILURE;
    }
    if (listen(server_fd, BACKLOG) < 0) {
        perror("listen"); close(server_fd); return EXIT_FAILURE;
    }

    printf("Serving '%s' at http://localhost:%d (Ctrl+C to stop)\n", root, port);
    while (running) {
        struct sockaddr_in client_address;
        socklen_t client_length = sizeof(client_address);
        int client_fd = accept(server_fd, (struct sockaddr *)&client_address, &client_length);
        if (client_fd < 0) {
            if (errno == EINTR || !running) continue;
            perror("accept");
            continue;
        }
        handle_client(client_fd, root);
        close(client_fd);
    }

    if (server_fd >= 0) close(server_fd);
    puts("Server stopped.");
    return EXIT_SUCCESS;
}

