#define _POSIX_C_SOURCE 200809L

#include "transport.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#define TRANSPORT_MAX_CONNS   64U
#define TRANSPORT_MAX_EVENTS  32
#define TRANSPORT_RX_BUF_SIZE 512U

typedef struct {
    bool in_use;
    int fd;
    bool is_serial;
    char transport_name[16];
    bool has_dev_id;
    uint16_t dev_id;
    proto_parser_t parser;
} transport_conn_t;

struct transport_ctx {
    int epfd;
    int listen_fd;
    int wakeup_fd;
    bool running;
    pthread_t io_tid;
    pthread_mutex_t lock;
    msg_queue_t *queue;
    transport_conn_t conns[TRANSPORT_MAX_CONNS];
};

typedef struct {
    transport_t *tr;
    transport_conn_t *conn;
} feed_ctx_t;

static bool set_nonblocking(int fd) {
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0) {
        return false;
    }
    return fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
}

static bool epoll_add_fd(int epfd, int fd) {
    struct epoll_event ev;
    memset(&ev, 0, sizeof(ev));
    ev.events = EPOLLIN;
    ev.data.fd = fd;
    return epoll_ctl(epfd, EPOLL_CTL_ADD, fd, &ev) == 0;
}

static bool baud_to_speed(uint32_t baud, speed_t *out) {
    switch (baud) {
        case 9600U:   *out = B9600;   return true;
        case 19200U:  *out = B19200;  return true;
        case 38400U:  *out = B38400;  return true;
        case 57600U:  *out = B57600;  return true;
        case 115200U: *out = B115200; return true;
        case 230400U: *out = B230400; return true;
#ifdef B460800
        case 460800U: *out = B460800; return true;
#endif
#ifdef B921600
        case 921600U: *out = B921600; return true;
#endif
        default:
            return false;
    }
}

static int open_serial_port(const char *dev, uint32_t baud) {
    speed_t speed = B115200;
    if (!baud_to_speed(baud, &speed)) {
        fprintf(stderr, "[transport] unsupported serial baud rate: %u\n", (unsigned int)baud);
        return -1;
    }

    int fd = open(dev, O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (fd < 0) {
        perror("[transport] open serial");
        return -1;
    }

    struct termios tio;
    if (tcgetattr(fd, &tio) != 0) {
        perror("[transport] tcgetattr");
        close(fd);
        return -1;
    }

    /* Strict POSIX raw 8N1 mode: preserve binary bytes (0x03/0x0D/0x11/0x13), no echo */
    tio.c_iflag &= (tcflag_t)~(IGNBRK | BRKINT | PARMRK | ISTRIP |
                               INLCR | IGNCR | ICRNL | IXON | IXOFF | IXANY);
    tio.c_oflag &= (tcflag_t)~OPOST;
    tio.c_lflag &= (tcflag_t)~(ECHO | ECHONL | ICANON | ISIG | IEXTEN);
    tio.c_cflag &= (tcflag_t)~(CSIZE | PARENB | CSTOPB);
#ifdef CRTSCTS
    tio.c_cflag &= (tcflag_t)~CRTSCTS;
#endif
    tio.c_cflag |= (tcflag_t)(CS8 | CREAD | CLOCAL);
    tio.c_cc[VMIN] = 0U;
    tio.c_cc[VTIME] = 0U;

    (void)cfsetispeed(&tio, speed);
    (void)cfsetospeed(&tio, speed);
    (void)tcflush(fd, TCIOFLUSH);

    if (tcsetattr(fd, TCSANOW, &tio) != 0) {
        perror("[transport] tcsetattr");
        close(fd);
        return -1;
    }

    return fd;
}

static int create_tcp_listener(uint16_t port) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        perror("[transport] socket");
        return -1;
    }

    int opt = 1;
    (void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &opt, (socklen_t)sizeof(opt));

    if (!set_nonblocking(fd)) {
        perror("[transport] fcntl O_NONBLOCK");
        close(fd);
        return -1;
    }

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(port);

    if (bind(fd, (struct sockaddr *)&addr, (socklen_t)sizeof(addr)) < 0) {
        perror("[transport] bind");
        close(fd);
        return -1;
    }

    if (listen(fd, 32) < 0) {
        perror("[transport] listen");
        close(fd);
        return -1;
    }

    return fd;
}

static transport_conn_t *find_conn_by_fd_locked(transport_t *tr, int fd) {
    for (size_t i = 0U; i < TRANSPORT_MAX_CONNS; ++i) {
        if (tr->conns[i].in_use && (tr->conns[i].fd == fd)) {
            return &tr->conns[i];
        }
    }
    return NULL;
}

static transport_conn_t *alloc_conn_locked(transport_t *tr,
                                           int fd,
                                           bool is_serial,
                                           const char *name) {
    for (size_t i = 0U; i < TRANSPORT_MAX_CONNS; ++i) {
        if (!tr->conns[i].in_use) {
            transport_conn_t *c = &tr->conns[i];
            memset(c, 0, sizeof(*c));
            c->in_use = true;
            c->fd = fd;
            c->is_serial = is_serial;
            snprintf(c->transport_name, sizeof(c->transport_name), "%s", name);
            proto_parser_init(&c->parser);
            return c;
        }
    }
    return NULL;
}

static void on_frame_decoded(const proto_frame_t *frame, void *user_ctx) {
    feed_ctx_t *fctx = (feed_ctx_t *)user_ctx;
    transport_conn_t *c = fctx->conn;

    c->has_dev_id = true;
    c->dev_id = frame->dev_id;

    gateway_msg_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.type = GW_MSG_FRAME;
    msg.conn_fd = c->fd;
    snprintf(msg.transport, sizeof(msg.transport), "%s", c->transport_name);
    msg.dev_id = frame->dev_id;
    msg.rx_ts = (int64_t)time(NULL);
    msg.parser_crc_errors = c->parser.stats.crc_errors;
    msg.frame = *frame;

    (void)msg_queue_try_push(fctx->tr->queue, &msg);
}

static void handle_accept(transport_t *tr) {
    for (;;) {
        struct sockaddr_in peer;
        socklen_t peer_len = (socklen_t)sizeof(peer);
        int cfd = accept(tr->listen_fd, (struct sockaddr *)&peer, &peer_len);
        if (cfd < 0) {
            if ((errno == EAGAIN) || (errno == EWOULDBLOCK)) {
                break;
            }
            if (errno == EINTR) {
                continue;
            }
            perror("[transport] accept");
            break;
        }

        if (!set_nonblocking(cfd)) {
            close(cfd);
            continue;
        }

        pthread_mutex_lock(&tr->lock);
        transport_conn_t *c = alloc_conn_locked(tr, cfd, false, "tcp");
        if (c == NULL) {
            pthread_mutex_unlock(&tr->lock);
            fprintf(stderr, "[transport] max connections (%u) reached, rejecting fd=%d\n",
                    (unsigned int)TRANSPORT_MAX_CONNS, cfd);
            close(cfd);
            continue;
        }
        if (!epoll_add_fd(tr->epfd, cfd)) {
            c->in_use = false;
            pthread_mutex_unlock(&tr->lock);
            close(cfd);
            continue;
        }
        pthread_mutex_unlock(&tr->lock);
    }
}

static void close_conn_by_fd(transport_t *tr, int fd) {
    bool emit_disconnect = false;
    gateway_msg_t msg;
    memset(&msg, 0, sizeof(msg));

    pthread_mutex_lock(&tr->lock);
    transport_conn_t *c = find_conn_by_fd_locked(tr, fd);
    if (c != NULL) {
        if (c->has_dev_id) {
            emit_disconnect = true;
            msg.type = GW_MSG_DISCONNECT;
            msg.conn_fd = c->fd;
            snprintf(msg.transport, sizeof(msg.transport), "%s", c->transport_name);
            msg.dev_id = c->dev_id;
            msg.rx_ts = (int64_t)time(NULL);
        }
        (void)epoll_ctl(tr->epfd, EPOLL_CTL_DEL, c->fd, NULL);
        close(c->fd);
        c->in_use = false;
        c->fd = -1;
    }
    pthread_mutex_unlock(&tr->lock);

    if (emit_disconnect) {
        (void)msg_queue_try_push(tr->queue, &msg);
    }
}

static void handle_client_readable(transport_t *tr, int fd) {
    uint8_t buf[TRANSPORT_RX_BUF_SIZE];
    bool need_close = false;
    bool is_serial = false;

    pthread_mutex_lock(&tr->lock);
    transport_conn_t *init_c = find_conn_by_fd_locked(tr, fd);
    if (init_c != NULL) {
        is_serial = init_c->is_serial;
    }
    pthread_mutex_unlock(&tr->lock);

    for (;;) {
        ssize_t n = read(fd, buf, sizeof(buf));
        if (n > 0) {
            pthread_mutex_lock(&tr->lock);
            transport_conn_t *c = find_conn_by_fd_locked(tr, fd);
            if (c != NULL) {
                feed_ctx_t fctx = {.tr = tr, .conn = c};
                (void)proto_parser_feed(&c->parser, buf, (size_t)n, on_frame_decoded, &fctx);
            }
            pthread_mutex_unlock(&tr->lock);
        } else if (n == 0) {
            /* On TTY/serial with VMIN=0, VTIME=0, read()==0 means no more bytes now (not EOF). */
            if (!is_serial) {
                need_close = true;
            }
            break;
        } else {
            if (errno == EINTR) {
                continue;
            }
            if ((errno == EAGAIN) || (errno == EWOULDBLOCK)) {
                break;
            }
            need_close = true;
            break;
        }
    }

    if (need_close) {
        close_conn_by_fd(tr, fd);
    }
}

static void *io_thread_entry(void *arg) {
    transport_t *tr = (transport_t *)arg;
    struct epoll_event events[TRANSPORT_MAX_EVENTS];

    for (;;) {
        pthread_mutex_lock(&tr->lock);
        bool keep_running = tr->running;
        pthread_mutex_unlock(&tr->lock);
        if (!keep_running) {
            break;
        }

        int nfds = epoll_wait(tr->epfd, events, TRANSPORT_MAX_EVENTS, 500);
        if (nfds < 0) {
            if (errno == EINTR) {
                continue;
            }
            perror("[transport] epoll_wait");
            break;
        }

        for (int i = 0; i < nfds; ++i) {
            int fd = events[i].data.fd;
            uint32_t ev = events[i].events;

            if (fd == tr->wakeup_fd) {
                uint64_t val = 0U;
                ssize_t r = read(tr->wakeup_fd, &val, sizeof(val));
                (void)r;
                continue;
            }

            if (fd == tr->listen_fd) {
                handle_accept(tr);
                continue;
            }

            if ((ev & (EPOLLERR | EPOLLHUP)) != 0U) {
                if ((ev & EPOLLIN) != 0U) {
                    handle_client_readable(tr, fd);
                }
                close_conn_by_fd(tr, fd);
                continue;
            }

            if ((ev & EPOLLIN) != 0U) {
                handle_client_readable(tr, fd);
            }
        }
    }

    return NULL;
}

transport_t *transport_start(const transport_config_t *cfg, msg_queue_t *queue) {
    if ((cfg == NULL) || (queue == NULL)) {
        return NULL;
    }

    transport_t *tr = (transport_t *)calloc(1U, sizeof(*tr));
    if (tr == NULL) {
        return NULL;
    }
    tr->epfd = -1;
    tr->listen_fd = -1;
    tr->wakeup_fd = -1;
    tr->queue = queue;

    if (pthread_mutex_init(&tr->lock, NULL) != 0) {
        free(tr);
        return NULL;
    }

    tr->epfd = epoll_create1(0);
    if (tr->epfd < 0) {
        perror("[transport] epoll_create1");
        goto fail;
    }

    tr->wakeup_fd = eventfd(0U, EFD_NONBLOCK);
    if (tr->wakeup_fd < 0) {
        perror("[transport] eventfd");
        goto fail;
    }
    if (!epoll_add_fd(tr->epfd, tr->wakeup_fd)) {
        goto fail;
    }

    if (cfg->tcp_port > 0U) {
        tr->listen_fd = create_tcp_listener(cfg->tcp_port);
        if (tr->listen_fd < 0) {
            goto fail;
        }
        if (!epoll_add_fd(tr->epfd, tr->listen_fd)) {
            goto fail;
        }
    }

    if ((cfg->serial_dev != NULL) && (cfg->serial_dev[0] != '\0')) {
        uint32_t baud = (cfg->serial_baud > 0U) ? cfg->serial_baud : 115200U;
        int sfd = open_serial_port(cfg->serial_dev, baud);
        if (sfd < 0) {
            goto fail;
        }
        transport_conn_t *sc = alloc_conn_locked(tr, sfd, true, "serial");
        if ((sc == NULL) || !epoll_add_fd(tr->epfd, sfd)) {
            if (sc != NULL) {
                sc->in_use = false;
            }
            close(sfd);
            goto fail;
        }
    }

    tr->running = true;
    if (pthread_create(&tr->io_tid, NULL, io_thread_entry, tr) != 0) {
        tr->running = false;
        goto fail;
    }

    return tr;

fail:
    for (size_t i = 0U; i < TRANSPORT_MAX_CONNS; ++i) {
        if (tr->conns[i].in_use && (tr->conns[i].fd >= 0)) {
            close(tr->conns[i].fd);
            tr->conns[i].in_use = false;
        }
    }
    if (tr->listen_fd >= 0) {
        close(tr->listen_fd);
    }
    if (tr->wakeup_fd >= 0) {
        close(tr->wakeup_fd);
    }
    if (tr->epfd >= 0) {
        close(tr->epfd);
    }
    pthread_mutex_destroy(&tr->lock);
    free(tr);
    return NULL;
}

void transport_stop(transport_t *tr) {
    if (tr == NULL) {
        return;
    }

    pthread_mutex_lock(&tr->lock);
    tr->running = false;
    pthread_mutex_unlock(&tr->lock);

    if (tr->wakeup_fd >= 0) {
        uint64_t one = 1U;
        ssize_t w = write(tr->wakeup_fd, &one, sizeof(one));
        (void)w;
    }

    (void)pthread_join(tr->io_tid, NULL);

    pthread_mutex_lock(&tr->lock);
    for (size_t i = 0U; i < TRANSPORT_MAX_CONNS; ++i) {
        if (tr->conns[i].in_use && (tr->conns[i].fd >= 0)) {
            close(tr->conns[i].fd);
            tr->conns[i].in_use = false;
            tr->conns[i].fd = -1;
        }
    }
    pthread_mutex_unlock(&tr->lock);

    if (tr->listen_fd >= 0) {
        close(tr->listen_fd);
    }
    if (tr->wakeup_fd >= 0) {
        close(tr->wakeup_fd);
    }
    if (tr->epfd >= 0) {
        close(tr->epfd);
    }
    pthread_mutex_destroy(&tr->lock);
    free(tr);
}

bool transport_send_to_device(transport_t *tr,
                              uint16_t dev_id,
                              const uint8_t *data,
                              size_t len) {
    if ((tr == NULL) || (data == NULL) || (len == 0U)) {
        return false;
    }

    pthread_mutex_lock(&tr->lock);
    transport_conn_t *target = NULL;
    for (size_t i = 0U; i < TRANSPORT_MAX_CONNS; ++i) {
        if (tr->conns[i].in_use && tr->conns[i].has_dev_id && (tr->conns[i].dev_id == dev_id)) {
            target = &tr->conns[i];
            break;
        }
    }
    if (target == NULL) {
        pthread_mutex_unlock(&tr->lock);
        return false;
    }

    size_t sent = 0U;
    int retries = 0;
    while (sent < len) {
        ssize_t n;
        if (target->is_serial) {
            n = write(target->fd, data + sent, len - sent);
        } else {
            n = send(target->fd, data + sent, len - sent, MSG_NOSIGNAL);
        }

        if (n > 0) {
            sent += (size_t)n;
        } else if ((n < 0) && (errno == EINTR)) {
            continue;
        } else if ((n < 0) && ((errno == EAGAIN) || (errno == EWOULDBLOCK)) && (retries < 10)) {
            retries++;
            struct timespec ts = {.tv_sec = 0, .tv_nsec = 2000000L}; /* 2ms */
            (void)nanosleep(&ts, NULL);
        } else {
            pthread_mutex_unlock(&tr->lock);
            return false;
        }
    }

    pthread_mutex_unlock(&tr->lock);
    return true;
}
