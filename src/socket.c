#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <errno.h>
#include <arpa/inet.h>     /* inet_ntoa */
#include <netdb.h>         /* gethostname */
#include <netinet/in.h>    /* struct sockaddr_in */

#include "socket.h"

void setup_server_socket(struct listen_sock *s, int port_number) {
    if(!(s->addr = malloc(sizeof(struct sockaddr_in)))) {
        perror("malloc");
        exit(1);
    }
    // Allow sockets across machines.
    s->addr->sin_family = AF_INET;
    // The port the process will listen on.
    s->addr->sin_port = htons(port_number);
    // Clear this field; sin_zero is used for padding for the struct.
    memset(&(s->addr->sin_zero), 0, 8);
    // Listen on all network interfaces.
    s->addr->sin_addr.s_addr = INADDR_ANY;

    s->sock_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (s->sock_fd < 0) {
        perror("server socket");
        exit(1);
    }

    // Make sure we can reuse the port immediately after the
    // server terminates. Avoids the "address in use" error
    int on = 1;
    int status = setsockopt(s->sock_fd, SOL_SOCKET, SO_REUSEADDR,
        (const char *) &on, sizeof(on));
    if (status < 0) {
        perror("setsockopt");
        exit(1);
    }

    // Bind the selected port to the socket.
    if (bind(s->sock_fd, (struct sockaddr *)s->addr, sizeof(*(s->addr))) < 0) {
        perror("server: bind");
        close(s->sock_fd);
        exit(1);
    }

    // Announce willingness to accept connections on this socket.
    if (listen(s->sock_fd, MAX_BACKLOG) < 0) {
        perror("server: listen");
        close(s->sock_fd);
        exit(1);
    }
}

/* Insert helper functions from last week here. */

int find_network_newline(const char *buf, int inbuf) {
    for (int i = 0; i < inbuf - 1; i++) {
        if (buf[i] == '\r' && buf[i + 1] == '\n') {
            return i + 2;
        }
    }
    return -1;
}

int read_from_socket(int sock_fd, char *buf, int *inbuf) {
    int room_left = BUF_SIZE - 1 - *inbuf;
    if (room_left <= 0) { return -1; }

    int num_read = read(sock_fd, buf + *inbuf, room_left);
    if (num_read < 0) { return -1; }
    if (num_read == 0) { return 1; }

    *inbuf += num_read;
    buf[*inbuf] = '\0';
    if (find_network_newline(buf, *inbuf) != -1) { return 0; }
    if (*inbuf == BUF_SIZE - 1) { return -1; }

    return 2;
}

int get_message(char **dst, char *src, int *inbuf) {
    int message_end = find_network_newline(src, *inbuf);
    if (message_end == -1) { return 1; }

    int message_len = message_end - 2;
    *dst = malloc(message_len + 1);
    if (*dst == NULL) { return 1; }

    memcpy(*dst, src, message_len);
    (*dst)[message_len] = '\0';
    memmove(src, src + message_end, *inbuf - message_end);
    *inbuf -= message_end;
    src[*inbuf] = '\0';

    return 0;
}

/* Helper function to be completed for this week. */

int write_to_socket(int sock_fd, char *buf, int len) {
    int total_written = 0;
    while (total_written < len) {
        int num_written = write(sock_fd, buf + total_written,
            len - total_written);

        if (num_written < 0) {
            if (errno == EINTR) { continue; }
            if (errno == EPIPE || errno == ECONNRESET) { return 2; }
            return 1;
        }

        if (num_written == 0) { return 2; }
        total_written += num_written;
    }
    return 0;
}
