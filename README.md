# C Web Server

A small HTTP/1.0 and HTTP/1.1 static-file server written in C with POSIX sockets. It is intentionally dependency-free and demonstrates TCP/IP communication, request parsing, response construction, file I/O, socket lifecycle management, MIME types, and basic web-server security.

## Features

- TCP server using `socket`, `bind`, `listen`, `accept`, `recv`, and `send`
- `GET` and `HEAD` request handling
- Static files and directory `index.html` pages
- HTTP status responses: 200, 400, 403, 404, 405, 414, and 431
- MIME type detection and path-traversal protection
- Configurable port and document root
- Graceful shutdown with Ctrl+C

## Build and run

Requires Linux, macOS, or WSL with a C compiler and Make.

```sh
make
./webserver
```

Then open <http://localhost:8080>.

To choose another port or directory:

```sh
./webserver 9000 ./public
```

You can also compile without Make:

```sh
cc -std=c11 -O2 -Wall -Wextra -Wpedantic server.c -o webserver
```

## Try it from a terminal

```sh
curl -i http://localhost:8080/
curl -I http://localhost:8080/style.css
curl -i http://localhost:8080/missing.html
```

## Design

The server creates a listening TCP socket and accepts clients in a loop. For each connection it reads one HTTP request, validates the request line, maps the URL to a file beneath the document root, sends headers and file bytes, then closes the connection. It is single-threaded by design, which keeps the networking flow easy to study; a production extension would dispatch clients to worker threads and add timeouts, TLS, logging, and HTTP keep-alive.

