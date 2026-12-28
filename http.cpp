#include "http.hpp"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/socket.h>

namespace rkrobot {
namespace {

constexpr std::size_t kMaxHeaderBytes = 64u * 1024u;

std::string lower(std::string text) {
    for (char& c : text) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return text;
}

std::string trim(const std::string& text) {
    size_t begin = text.find_first_not_of(" \t");
    if (begin == std::string::npos) {
        return {};
    }
    size_t end = text.find_last_not_of(" \t\r");
    return text.substr(begin, end - begin + 1);
}

bool recv_into(int fd, std::string& buffer, size_t wanted, std::string& error) {
    char chunk[8192];
    while (buffer.size() < wanted) {
        ssize_t got = recv(fd, chunk, sizeof(chunk), 0);
        if (got < 0) {
            if (errno == EINTR) {
                continue;
            }
            error = "socket read failed";
            return false;
        }
        if (got == 0) {
            error = "connection closed before the request completed";
            return false;
        }
        buffer.append(chunk, static_cast<size_t>(got));
    }
    return true;
}

}  // namespace

bool read_request(int fd, std::size_t max_body, Request& request, std::string& error) {
    request = Request();
    std::string buffer;
    char chunk[8192];
    size_t header_end = std::string::npos;
    while ((header_end = buffer.find("\r\n\r\n")) == std::string::npos) {
        ssize_t got = recv(fd, chunk, sizeof(chunk), 0);
        if (got < 0) {
            if (errno == EINTR) {
                continue;
            }
            error = "socket read failed";
            return false;
        }
        if (got == 0) {
            error = "connection closed before headers";
            return false;
        }
        buffer.append(chunk, static_cast<size_t>(got));
        if (buffer.size() > kMaxHeaderBytes) {
            error = "request headers too large";
            return false;
        }
    }

    std::string head = buffer.substr(0, header_end);
    size_t line_end = head.find("\r\n");
    std::string first = head.substr(0, line_end);
    std::string rest_headers = line_end == std::string::npos ? "" : head.substr(line_end + 2);

    size_t first_space = first.find(' ');
    size_t second_space = first_space == std::string::npos ? std::string::npos : first.find(' ', first_space + 1);
    if (first_space == std::string::npos || second_space == std::string::npos) {
        error = "malformed request line";
        return false;
    }
    request.method = first.substr(0, first_space);
    request.target = first.substr(first_space + 1, second_space - first_space - 1);
    size_t query = request.target.find('?');
    request.path = request.target.substr(0, query == std::string::npos ? request.target.size() : query);

    size_t position = 0;
    while (position < rest_headers.size()) {
        size_t end = rest_headers.find("\r\n", position);
        if (end == std::string::npos) {
            end = rest_headers.size();
        }
        std::string line = rest_headers.substr(position, end - position);
        position = end + 2;
        size_t colon = line.find(':');
        if (colon == std::string::npos) {
            continue;
        }
        request.headers[lower(trim(line.substr(0, colon)))] = trim(line.substr(colon + 1));
    }

    std::size_t length = 0;
    auto it = request.headers.find("content-length");
    if (it != request.headers.end()) {
        errno = 0;
        char* end = nullptr;
        unsigned long long parsed = std::strtoull(it->second.c_str(), &end, 10);
        if (errno != 0 || !end || *end != '\0') {
            error = "invalid Content-Length";
            return false;
        }
        length = static_cast<std::size_t>(parsed);
    }
    if (length > max_body) {
        error = "request body too large";
        return false;
    }

    request.body = buffer.substr(header_end + 4);
    if (request.body.size() > length) {
        request.body.resize(length);
    }
    if (!recv_into(fd, request.body, length, error)) {
        return false;
    }
    return true;
}

const char* status_text(int status) {
    switch (status) {
        case 200: return "OK";
        case 400: return "Bad Request";
        case 404: return "Not Found";
        case 405: return "Method Not Allowed";
        case 413: return "Payload Too Large";
        case 429: return "Too Many Requests";
        case 500: return "Internal Server Error";
        case 503: return "Service Unavailable";
        default: return "Error";
    }
}

void write_response(int fd, int status, const std::string& body, const std::string& content_type) {
    std::string response = "HTTP/1.1 " + std::to_string(status) + " " + status_text(status) + "\r\n";
    response += "Content-Type: " + content_type + "\r\n";
    response += "Content-Length: " + std::to_string(body.size()) + "\r\n";
    response += "Connection: close\r\n\r\n";
    response += body;
    size_t sent = 0;
    while (sent < response.size()) {
        ssize_t written = send(fd, response.data() + sent, response.size() - sent, MSG_NOSIGNAL);
        if (written <= 0) {
            if (written < 0 && errno == EINTR) {
                continue;
            }
            const int failure = written == 0 ? EIO : errno;
            std::fprintf(stderr, "response_send_failed status=%d errno=%d sent_bytes=%zu\n",
                         status, failure, sent);
            return;
        }
        sent += static_cast<size_t>(written);
    }
}

}  // namespace rkrobot
