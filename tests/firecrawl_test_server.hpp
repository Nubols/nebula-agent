#pragma once

#include <arpa/inet.h>
#include <atomic>
#include <cctype>
#include <cstdlib>
#include <mutex>
#include <netinet/in.h>
#include <poll.h>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <utility>

struct CapturedHttpRequest {
    std::string method;
    std::string path;
    std::string headers;
    std::string body;
};

class FirecrawlTestServer {
public:
    // extra_headers are raw "Name: value\r\n" lines added to every response.
    explicit FirecrawlTestServer(std::string body, std::string status = "200 OK", std::string extra_headers = "")
        : response_body_(std::move(body))
        , response_status_(std::move(status))
        , extra_headers_(std::move(extra_headers)) {
        fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
        if (fd_ < 0)
            std::abort();
        int reuse = 1;
        ::setsockopt(fd_, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));

        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (::bind(fd_, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0)
            std::abort();
        if (::listen(fd_, 4) != 0)
            std::abort();
        socklen_t size = sizeof(address);
        if (::getsockname(fd_, reinterpret_cast<sockaddr*>(&address), &size) != 0)
            std::abort();
        port_ = ntohs(address.sin_port);
        worker_ = std::thread([this] {
            serve();
        });
    }

    ~FirecrawlTestServer() {
        stopping_.store(true);
        ::shutdown(fd_, SHUT_RDWR);
        ::close(fd_);
        if (worker_.joinable())
            worker_.join();
    }

    FirecrawlTestServer(const FirecrawlTestServer&) = delete;
    FirecrawlTestServer& operator=(const FirecrawlTestServer&) = delete;

    std::string base_url() const {
        return "http://127.0.0.1:" + std::to_string(port_);
    }

    CapturedHttpRequest request() const {
        std::lock_guard<std::mutex> lock(request_mutex_);
        return request_;
    }

private:
    static std::size_t content_length(const std::string& headers) {
        std::string lower = headers;
        for (char& ch : lower)
            ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        const std::string key = "content-length:";
        const std::size_t start = lower.find(key);
        if (start == std::string::npos)
            return 0;
        const std::size_t value = start + key.size();
        return static_cast<std::size_t>(std::strtoull(headers.c_str() + value, nullptr, 10));
    }

    static void send_all(int client, const std::string& data) {
        std::size_t offset = 0;
        while (offset < data.size()) {
            const ssize_t sent = ::send(client, data.data() + offset, data.size() - offset, MSG_NOSIGNAL);
            if (sent <= 0)
                return;
            offset += static_cast<std::size_t>(sent);
        }
    }

    void serve_client(int client) {
        std::string raw;
        char chunk[4096];
        std::size_t header_end = std::string::npos;
        std::size_t expected_size = 0;
        while (raw.size() < 1024 * 1024) {
            const ssize_t bytes = ::recv(client, chunk, sizeof(chunk), 0);
            if (bytes <= 0)
                break;
            raw.append(chunk, static_cast<std::size_t>(bytes));
            if (header_end == std::string::npos) {
                header_end = raw.find("\r\n\r\n");
                if (header_end != std::string::npos)
                    expected_size = header_end + 4 + content_length(raw.substr(0, header_end));
            }
            if (header_end != std::string::npos && raw.size() >= expected_size)
                break;
        }

        CapturedHttpRequest captured;
        const std::size_t first_space = raw.find(' ');
        const std::size_t second_space = first_space == std::string::npos ? std::string::npos : raw.find(' ', first_space + 1);
        captured.method = first_space == std::string::npos ? std::string() : raw.substr(0, first_space);
        captured.path =
            second_space == std::string::npos ? std::string() : raw.substr(first_space + 1, second_space - first_space - 1);
        if (header_end != std::string::npos) {
            captured.headers = raw.substr(0, header_end);
            captured.body = raw.substr(header_end + 4);
        }
        {
            std::lock_guard<std::mutex> lock(request_mutex_);
            request_ = std::move(captured);
        }

        const std::string response = "HTTP/1.1 " + response_status_ +
                                     "\r\n"
                                     "Content-Type: application/json\r\n" +
                                     extra_headers_ + "Content-Length: " + std::to_string(response_body_.size()) +
                                     "\r\n"
                                     "Connection: close\r\n\r\n" +
                                     response_body_;
        send_all(client, response);
    }

    void serve() {
        while (!stopping_.load()) {
            pollfd descriptor{fd_, POLLIN, 0};
            if (::poll(&descriptor, 1, 100) <= 0)
                continue;
            const int client = ::accept(fd_, nullptr, nullptr);
            if (client < 0)
                continue;
            serve_client(client);
            ::close(client);
        }
    }

    int fd_ = -1;
    unsigned short port_ = 0;
    std::string response_body_;
    std::string response_status_;
    std::string extra_headers_;
    std::atomic<bool> stopping_{false};
    mutable std::mutex request_mutex_;
    CapturedHttpRequest request_;
    std::thread worker_;
};
