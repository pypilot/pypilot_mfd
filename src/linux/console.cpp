/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@gmail.com>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <deque>
#include <fcntl.h>
#include <poll.h>
#include <termios.h>
#include <unistd.h>
#include "platform.h"
#include "linenoise.h"
#include "settings.h"
#include "display.h"
#include "nmea.h"
#include "serial.h"

namespace {
linenoiseState editor{};
char edit_buffer[4096];
std::deque<unsigned char> input;
std::string line_buffer;
int saved_flags = -1;
bool terminal, editing, starting_editor, ended, previous_cr, discard_line;
int64_t partial_key_since;
}

// The editor normally flushes unread input on every raw-mode transition.
// This event-driven client must retain bytes received between rendering frames.
extern "C" int linux_console_tcsetattr(int fd, int action, const termios *attributes)
{
    termios output = *attributes;
    // Linenoise disables output processing along with raw input. Background
    // printf/log output still uses LF, so retain LF -> CRLF while editing.
    // Change only the editor's raw-mode request, not its saved restore state.
    if (starting_editor) output.c_oflag = OPOST | ONLCR;
    return tcsetattr(fd, action == TCSAFLUSH ? TCSANOW : action, &output);
}

static ssize_t queued_read(int, void *buffer, size_t length)
{
    if (input.empty()) { errno = EAGAIN; return -1; }
    size_t n = 0;
    while (n < length && !input.empty()) {
        static_cast<char *>(buffer)[n++] = input.front();
        input.pop_front();
    }
    return n;
}

void linux_console_setup(completion_callback completion)
{
    if (pypilot_service_mode) return;
    saved_flags = fcntl(STDIN_FILENO, F_GETFL);
    if (saved_flags < 0) { ended = true; return; }
    if (fcntl(STDIN_FILENO, F_SETFL, saved_flags | O_NONBLOCK) < 0) {
        perror("stdin");
        ended = true;
        return;
    }
    terminal = isatty(STDIN_FILENO) && isatty(STDOUT_FILENO);
    linenoiseSetCompletionCallback(completion);
    linenoiseSetReadFunction(queued_read);
    linenoiseHistorySetMaxLen(100);
    if (terminal) linenoiseHistoryLoad("console.history");
}

void linux_console_hide() { if (editing) linenoiseHide(&editor); }
void linux_console_show() { if (editing) linenoiseShow(&editor); }

static void dispatch(const std::string &line)
{
    if (line.empty()) return;
    if (line[0] == '$' || line[0] == '!') {
        if (settings.input_usb && !serial_receive_nmea(line.c_str(), SerialNmeaPort::usb_device))
            ESP_LOGW("stdin", "Rejected NMEA sentence");
    } else if (serial_process_line(line) && terminal)
        linenoiseHistoryAdd(line.c_str());
}

// Feed the editor only complete key sequences, including sequences split
// across reads. Ordinary NMEA/command bytes all use this same input queue.
static bool complete_key()
{
    if (input.empty()) return false;
    unsigned char c = input.front();
    size_t need = 1;
    if (c == 27) {
        need = 3;
        if (input.size() >= 3 && input[1] == '[' && input[2] >= '0' && input[2] <= '9')
            need = 4;
    } else if ((c & 0xe0) == 0xc0) need = 2;
    else if ((c & 0xf0) == 0xe0) need = 3;
    else if ((c & 0xf8) == 0xf0) need = 4;
    if (input.size() >= need) { partial_key_since = 0; return true; }
    if (!partial_key_since) partial_key_since = esp_timer_get_time();
    if (esp_timer_get_time() - partial_key_since > 250000) {
        input.pop_front(); // Ignore an incomplete escape/UTF-8 sequence.
        partial_key_since = 0;
    }
    return false;
}

void linux_console_poll()
{
    if (pypilot_service_mode) return;
    // Bound work per frame, so a busy pipe cannot starve buttons/rendering.
    if (!ended && input.size() < sizeof(edit_buffer)) {
        char buffer[4096];
        ssize_t n = read(STDIN_FILENO, buffer, sizeof(buffer));
        if (n == 0) ended = true;
        else if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
            perror("stdin");
            ended = true;
        }
        for (ssize_t i = 0; i < n; ++i) {
            unsigned char c = buffer[i];
            if (c == '\n' && previous_cr) { previous_cr = false; continue; }
            previous_cr = c == '\r';
            input.push_back(c == '\n' ? '\r' : c);
        }
    }
    unsigned lines = 0, bytes = 0;
    while (linux_running() && lines < 16 && bytes++ < 4096) {
        if (terminal) {
            if (!editing && !ended) {
                starting_editor = true;
                int result = linenoiseEditStart(&editor, STDIN_FILENO, STDOUT_FILENO,
                                               edit_buffer, sizeof(edit_buffer), "> ");
                starting_editor = false;
                if (result < 0) {
                    terminal = false; // A redirected/detached terminal still accepts lines.
                    continue;
                }
                editing = true;
            }
            if (!editing || !complete_key()) break;
            errno = 0;
            char *line = linenoiseEditFeed(&editor);
            if (line == linenoiseEditMore) continue;
            int error = errno;
            linenoiseEditStop(&editor);
            editing = false;
            if (!line) {
                if (error == EAGAIN || error == ENOENT) linux_request_quit();
                break;
            }
            dispatch(line);
            linenoiseFree(line);
            ++lines;
        } else {
            if (input.empty()) break;
            unsigned char c = input.front();
            input.pop_front();
            if (c == '\r') {
                if (!discard_line) dispatch(line_buffer);
                line_buffer.clear();
                discard_line = false;
                ++lines;
            } else if (!discard_line) {
                if (c == '\b' || c == 127) {
                    if (!line_buffer.empty()) line_buffer.pop_back();
                } else {
                    line_buffer += char(c);
                    if (line_buffer.size() >= sizeof(edit_buffer)) {
                        ESP_LOGW("stdin", "Discarding overlong input line");
                        line_buffer.clear();
                        discard_line = true;
                    }
                }
            }
        }
    }
    if (ended && input.empty()) {
        if (editing) { linenoiseEditStop(&editor); editing = false; }
        if (!terminal && !line_buffer.empty()) {
            dispatch(line_buffer); // A final unterminated line at EOF.
            line_buffer.clear();
        }
    }
}

void linux_console_write(const char *text)
{
    if (!settings.output_usb) return;
    linux_console_hide();
    fputs(text, stdout);
    fflush(stdout);
    linux_console_show();
}

void linux_console_wait(int milliseconds)
{
    // Wake the frame delay for input instead of waiting for the next frame.
    // Disable a closed/EOF descriptor so poll cannot spin on POLLHUP.
    pollfd fd{saved_flags >= 0 && !ended ? STDIN_FILENO : -1, POLLIN, 0};
    poll(&fd, 1, milliseconds);
    // Also drain queued bursts and expire incomplete key sequences on timeout.
    linux_console_poll();
}

void linux_console_shutdown()
{
    if (editing) { linenoiseEditStop(&editor); editing = false; }
    if (terminal) {
        linenoiseHistorySave("console.history");
        terminal = false;
    }
    if (saved_flags >= 0) {
        fcntl(STDIN_FILENO, F_SETFL, saved_flags);
        saved_flags = -1;
    }
}
