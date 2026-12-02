/* Copyright (C) 2026 Sean D'Epagnier <seandepagnier@proton.me>
 *
 * This Program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 3 of the License, or (at your option) any later version.
 */

#include "platform.h"
#include "web.h"
#include "web_app.h"
#include "web_dashboard.h"
#include "color_scheme.h"
#include "dashboard_layout.h"
#include <boost/asio.hpp>
#include <boost/beast.hpp>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <thread>

namespace net = boost::asio;
namespace beast = boost::beast;
namespace http = beast::http;
namespace websocket = beast::websocket;
using tcp = net::ip::tcp;
using Error = boost::system::error_code;

namespace {
constexpr size_t max_message = 16384, max_queue = 262144, max_events = 128;
enum class EventType { connected, message, pages, dashboard_message };
struct Event { uint64_t id; EventType type; bool data; std::string text, address; };
class Session;
class Server {
public:
    net::io_context io;
    tcp::acceptor acceptor{io};
    std::thread thread;
    // Only the I/O thread uses the sessions. Lock insert/erase so the main
    // thread can sleep while the set is empty.
    std::map<uint64_t, std::shared_ptr<Session>> sessions;
    std::atomic<unsigned> controls{0}, data_clients{0}, pending_posts{0};
    uint64_t next_id = 0;
    bool stopping = false;
    std::mutex mutex;
    std::condition_variable activity;
    std::deque<Event> events;
    size_t event_bytes = 0;

    void start();
    void accept();
    void stop();
    bool enqueue(Event event) {
        std::lock_guard<std::mutex> lock(mutex);
        if(events.size() >= max_events || event_bytes + event.text.size() > max_queue) return false;
        event_bytes += event.text.size(); events.push_back(std::move(event));
        activity.notify_one();
        return true;
    }
    bool next(Event &event) {
        std::lock_guard<std::mutex> lock(mutex);
        if(events.empty()) return false;
        event = std::move(events.front()); events.pop_front(); event_bytes -= event.text.size();
        return true;
    }
    void send(uint64_t id, bool data, std::string message, bool pages = false);
    void clear();
};

class Session : public std::enable_shared_from_this<Session> {
    Server &server;
    websocket::stream<beast::tcp_stream> ws;
    beast::flat_buffer buffer{dashboard_max_bytes + 8192};
    std::unique_ptr<http::request_parser<http::empty_body>> parser;
    http::request<http::empty_body> request;
    net::steady_timer request_timer;
    std::deque<std::string> output;
    size_t output_bytes = 0;
    bool closed = false, upgraded = false, head = false;
    std::string address;
public:
    const uint64_t id;
    bool data = false, dashboard = false;
    Session(Server &s, tcp::socket socket, uint64_t number)
        : server(s), ws(std::move(socket)), request_timer(s.io), id(number) {
        Error error;
        auto endpoint = beast::get_lowest_layer(ws).socket().local_endpoint(error);
        address = error ? "unknown" : endpoint.address().to_string();
    }
    bool is_websocket() const { return upgraded; }
    void close() {
        if(closed) return;
        closed = true;
        request_timer.cancel();
        Error error;
        beast::get_lowest_layer(ws).socket().shutdown(tcp::socket::shutdown_both, error);
        beast::get_lowest_layer(ws).socket().close(error);
        if(upgraded) {
            if(dashboard) web_dashboard_close(id);
            else --(data ? server.data_clients : server.controls);
        }
        std::lock_guard<std::mutex> lock(server.mutex);
        server.sessions.erase(id);
        // Keep output buffers alive until cancelled async writes complete.
    }
    void read_http() {
        if(closed) return;
        parser = std::make_unique<http::request_parser<http::empty_body>>();
        parser->header_limit(8192);
        parser->body_limit(boost::none); // Header only; reject bodies without allocating them.
        beast::get_lowest_layer(ws).expires_after(std::chrono::seconds(10));
        http::async_read_header(ws.next_layer(), buffer, *parser,
            [self=shared_from_this()](Error error, size_t) { self->on_http(error); });
    }
    void respond(http::status status, const std::string &body, const char *type,
                 bool gzip = false, bool keep_alive = true, const char *location = nullptr) {
        if(closed) return;
        request_timer.cancel();
        auto response = std::make_shared<http::response<http::string_body>>(status, request.version());
        response->set(http::field::server, "pypilot_mfd");
        response->set(http::field::content_type, type);
        if(gzip) response->set(http::field::content_encoding, "gzip");
        if(location) response->set(http::field::location, location);
        response->keep_alive(keep_alive && request.keep_alive());
        response->content_length(body.size());
        if(!head) response->body() = body;
        beast::get_lowest_layer(ws).expires_after(std::chrono::seconds(10));
        http::async_write(ws.next_layer(), *response,
            [self=shared_from_this(),response](Error error, size_t) {
                if(error || !response->keep_alive()) self->close();
                else self->read_http();
            });
    }
    void on_http(Error error) {
        if(closed) return;
        if(error) { close(); return; }
        request = parser->release();
        std::string path(request.target());
        path.resize(path.find('?') == std::string::npos ? path.size() : path.find('?'));
        head = request.method() == http::verb::head;
        if(path == "/update") {
            respond(http::status::not_implemented, "Firmware upload is unavailable in the Linux client.\n", "text/plain", false, false);
            return;
        }
        if(request.method() != http::verb::get && !head) {
            respond(http::status::method_not_allowed, "Use GET or HEAD.\n", "text/plain", false, false);
            return;
        }
        if(request.chunked() || (request.has_content_length() && request[http::field::content_length] != "0")) {
            respond(http::status::bad_request, "GET requests must not have a body.\n", "text/plain", false, false);
            return;
        }
        if(path == "/ws" || path == "/ws_data" || path == "/ws_dashboard") {
            if(!websocket::is_upgrade(request) || head) {
                respond(http::status::bad_request, "WebSocket upgrade required.\n", "text/plain", false, false);
                return;
            }
            data = path == "/ws_data";
            dashboard = path == "/ws_dashboard";
            beast::get_lowest_layer(ws).expires_never();
            auto timeout = websocket::stream_base::timeout::suggested(beast::role_type::server);
            timeout.handshake_timeout = std::chrono::seconds(5);
            timeout.idle_timeout = std::chrono::seconds(60);
            timeout.keep_alive_pings = true;
            ws.set_option(timeout);
            ws.read_message_max(dashboard ? dashboard_max_bytes : max_message);
            ws.async_accept(request, [self=shared_from_this()](Error error) {
                if(error || self->closed) { self->close(); return; }
                self->upgraded = true;
                // Register and close on this same I/O thread. A queued open can
                // otherwise run after a fast disconnect and leak a client slot.
                if(self->dashboard) {
                    self->send(web_dashboard_open(self->id));
                    self->read_ws();
                    return;
                }
                if(!self->dashboard) ++(self->data ? self->server.data_clients : self->server.controls);
                if(!self->server.enqueue({self->id, EventType::connected, self->data, {}, self->address})) {
                    self->close(); return;
                }
                self->read_ws();
            });
        } else if(path == "/api/color_schemes") {
            respond(http::status::ok,color_schemes_json(),"application/json",false);
        } else if(path == "/api/dashboard" || path == "/api/history") {
            auto result=web_dashboard_get(std::string(request.target()));
            respond(static_cast<http::status>(result.status),result.body,"application/json",false);
        } else if(path == "/display_pages") {
            if(!server.enqueue({id, EventType::pages, false, {}, address})) {
                respond(http::status::service_unavailable, "Server busy.\n", "text/plain", false, false);
                return;
            }
            request_timer.expires_after(std::chrono::seconds(5));
            request_timer.async_wait([self=shared_from_this()](Error error) { if(!error) self->close(); });
        } else if(path == "/canonical.html") {
            respond(http::status::found, "", "text/plain", false, true, "/");
        } else {
            WebAsset asset = web_asset(path);
            if(!asset.data) respond(http::status::not_found, "File not found.\n", "text/plain");
            else respond(http::status::ok, std::string(asset.data, asset.size), asset.content_type, true);
        }
    }
    void read_ws() {
        if(closed) return;
        ws.async_read(buffer, [self=shared_from_this()](Error error, size_t) {
            if(error || self->closed) { self->close(); return; }
            if(!self->ws.got_text()) { self->close(); return; }
            std::string message = beast::buffers_to_string(self->buffer.data());
            self->buffer.consume(self->buffer.size());
            if(!self->data && !self->server.enqueue({self->id, self->dashboard ? EventType::dashboard_message : EventType::message, false, std::move(message), self->address})) {
                self->close(); return;
            }
            self->read_ws();
        });
    }
    void send(std::string message) {
        if(closed || !upgraded) return;
        if(output.size() >= 64 || output_bytes + message.size() > max_queue) { close(); return; }
        bool writing = !output.empty();
        output_bytes += message.size(); output.push_back(std::move(message));
        if(!writing) write_ws();
    }
    void write_ws() {
        ws.text(true);
        ws.async_write(net::buffer(output.front()), [self=shared_from_this()](Error error, size_t) {
            if(error || self->closed) { self->close(); return; }
            self->output_bytes -= self->output.front().size(); self->output.pop_front();
            if(!self->output.empty()) self->write_ws();
        });
    }
};

void Server::accept()
{
    acceptor.async_accept([this](Error error, tcp::socket socket) {
        if(stopping) return;
        if(!error && sessions.size() < 32) {
            auto session = std::make_shared<Session>(*this, std::move(socket), ++next_id);
            {
                std::lock_guard<std::mutex> lock(mutex);
                sessions[session->id] = session;
            }
            activity.notify_one();
            session->read_http();
        }
        accept();
    });
}
void Server::start()
{
    tcp::endpoint endpoint(net::ip::make_address(host_options.web_bind), host_options.web_port);
    acceptor.open(endpoint.protocol());
    acceptor.set_option(net::socket_base::reuse_address(true));
    acceptor.bind(endpoint);
    acceptor.listen(16);
    accept();
    fprintf(stderr, "Web server listening on http://%s:%u/\n", host_options.web_bind.c_str(), acceptor.local_endpoint().port());
    thread = std::thread([this] { io.run(); });
}
void Server::stop()
{
    if(!thread.joinable()) return;
    net::post(io, [this] {
        stopping = true;
        Error error; acceptor.close(error);
        auto clients = sessions;
        for(auto &entry : clients) entry.second->close();
        io.stop();
    });
    thread.join();
}
void Server::send(uint64_t id, bool data, std::string message, bool pages)
{
    if(pending_posts.fetch_add(1) >= max_events) { --pending_posts; return; }
    net::post(io, [this,id,data,pages,message=std::move(message)] {
        --pending_posts;
        if(id) {
            auto it = sessions.find(id);
            if(it == sessions.end()) return;
            auto session = it->second;
            if(pages) session->respond(http::status::ok, message, "text/html; charset=utf-8");
            else session->send(message);
        } else {
            // Sending may close a slow client and erase it from sessions.
            for(auto it = sessions.begin(); it != sessions.end();) {
                auto session = (it++)->second;
                if(session->is_websocket() && !session->dashboard && session->data == data) session->send(message);
            }
        }
    });
}
void Server::clear()
{
    net::post(io, [this] {
        auto clients = sessions;
        for(auto &entry : clients) if(entry.second->is_websocket()) entry.second->close();
    });
}
std::unique_ptr<Server> server;
}

void web_setup()
{
    if(!host_options.web || !host_options.network) return;
    web_dashboard_setup();
    server = std::make_unique<Server>();
    try { server->start(); }
    catch(const std::exception &error) {
        throw std::runtime_error("Cannot start web server on " + host_options.web_bind + ":" +
            std::to_string(host_options.web_port) + ": " + error.what());
    }
}
void web_poll()
{
    if(!server) return;
    Event event;
    for(int n = 0; n < 16 && server->next(event); ++n) {
        if(event.type == EventType::pages) server->send(event.id, false, web_display_pages_html(), true);
        else if(event.type == EventType::dashboard_message) server->send(event.id,false,web_dashboard_receive(event.id,event.text));
        else if(event.type == EventType::connected) {
            if(event.data) server->send(event.id, true, web_display_data_json());
            else {
                server->send(event.id, false, web_settings_json());
                server->send(event.id, false, web_info_json(event.address));
                server->send(event.id, false, "{\"wifi_networks\":[]}");
            }
        } else {
            std::string error;
            if(web_apply_message(event.text, error)) server->send(0, false, web_settings_json());
            else server->send(event.id, false, web_error_json(error));
        }
    }
    for(auto &m:web_dashboard_poll()) server->send(m.client,false,std::move(m.body));
    int64_t now = esp_timer_get_time();
    static int64_t last_wind = 0, last_data = 0;
    if(now - last_wind >= 200000) {
        last_wind = now;
        if(server->controls) server->send(0, false, web_current_json());
    }
    if(now - last_data >= 2000000) {
        last_data = now;
        if(server->controls) server->send(0, false, web_sensors_json());
        if(server->data_clients) server->send(0, true, web_display_data_json());
    }
}
void web_update_wifi_networks() {} // Linux has no simulated AP scan results.
bool linux_web_idle()
{
    if (!server) return false;
    std::lock_guard<std::mutex> lock(server->mutex);
    return server->sessions.empty();
}

void linux_web_wait_for_client(unsigned milliseconds)
{
    std::unique_lock<std::mutex> lock(server->mutex);
    server->activity.wait_for(lock, std::chrono::milliseconds(milliseconds), [] {
        return !server->sessions.empty() || !server->events.empty();
    });
}

void web_clear_websockets() { if(server) server->clear(); }
void linux_web_shutdown()
{
    if(server) { server->stop(); server.reset(); }
}
