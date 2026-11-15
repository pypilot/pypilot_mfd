/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#pragma once
#include <cerrno>
#include <string>
#ifdef __linux__
#include <arpa/inet.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <fcntl.h>
#include <unistd.h>
#else
#include <lwip/sockets.h>
#endif

inline bool net_would_block()
{
    return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR;
}

inline bool net_nonblocking(int fd)
{
    int flags = fcntl(fd, F_GETFL, 0);
    return flags >= 0 && fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
}

// 0: still connecting, 1: connected, -1: failed. Never wait in the UI loop.
inline int net_connect_status(int fd)
{
    fd_set writable, errors;
    FD_ZERO(&writable); FD_ZERO(&errors);
    FD_SET(fd, &writable); FD_SET(fd, &errors);
    timeval timeout{};
    int result = select(fd + 1, nullptr, &writable, &errors, &timeout);
    if(result < 0) return errno == EINTR ? 0 : -1;
    if(!result) return 0;
    int error = 0;
    socklen_t length = sizeof error;
    if(getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &length) < 0) return -1;
    if(error) { errno = error; return -1; }
    return 1;
}

// Preserve short writes and EAGAIN, but bound memory and work for a slow peer.
inline bool net_flush(int fd, std::string &pending)
{
    if(pending.empty()) return true;
    size_t count = pending.size() < 4096 ? pending.size() : 4096;
#ifdef MSG_NOSIGNAL
    const int flags = MSG_NOSIGNAL;
#else
    const int flags = 0;
#endif
    int sent = send(fd, pending.data(), count, flags);
    if(sent < 0) return net_would_block();
    if(!sent) { errno = EPIPE; return false; }
    pending.erase(0, sent);
    return true;
}

inline bool net_queue(std::string &pending, const std::string &message)
{
    if(pending.size() + message.size() > 16384) { errno = ENOBUFS; return false; }
    pending += message;
    return true;
}
