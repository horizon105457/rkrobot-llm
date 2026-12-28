#ifndef RKROBOT_LLM_HTTP_HPP
#define RKROBOT_LLM_HTTP_HPP

#include <cstddef>
#include <map>
#include <string>

namespace rkrobot {

struct Request {
    std::string method;
    std::string target;
    std::string path;
    std::map<std::string, std::string> headers;
    std::string body;
};

// Reads one HTTP/1.1 request from a connected AF_UNIX socket. The body is
// bounded by max_body; oversized requests fail before allocation.
bool read_request(int fd, std::size_t max_body, Request& request, std::string& error);
void write_response(int fd, int status, const std::string& body, const std::string& content_type = "application/json");
const char* status_text(int status);

}  // namespace rkrobot

#endif
