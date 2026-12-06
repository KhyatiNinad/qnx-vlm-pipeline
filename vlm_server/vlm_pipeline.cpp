/*
 * vlm_pipeline.cpp - QNX llama.cpp vision-language inference pipeline.
 * QNX is a descriptor only. Not affiliated with BlackBerry/QNX.
 *
 * Encodes Frame pixels as 24-bit BMP + Base64 and sends OpenAI-compatible
 * multimodal vision requests (`image_url` + `text`) to `llama-server`.
 * Fails closed when `server_endpoint` is unreachable or returns an error.
 */
#include "vlm_pipeline.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <mutex>
#include <numeric>
#include <sstream>

#ifdef __QNXNTO__
#include <sys/neutrino.h>
#endif

#if defined(__unix__) || defined(__QNXNTO__)
#include <csignal>
#include <netdb.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/types.h>
#include <unistd.h>
#endif

namespace vlm {

namespace {

constexpr std::size_t kMaxFrameBytes = 64ULL * 1024ULL * 1024ULL;
constexpr std::size_t kMaxHttpResponseBytes = 4ULL * 1024ULL * 1024ULL;

std::string json_escape(const std::string& input) {
    std::string out;
    out.reserve(input.size() + 16);
    for (unsigned char uc : input) {
        switch (uc) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (uc < 0x20) {
                    char hex[7];
                    std::snprintf(hex, sizeof(hex), "\\u%04x", static_cast<unsigned int>(uc));
                    out += hex;
                } else {
                    out.push_back(static_cast<char>(uc));
                }
                break;
        }
    }
    return out;
}

std::string base64_encode(const std::vector<std::uint8_t>& data) {
    static constexpr char kB64[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((data.size() + 2) / 3) * 4);
    for (std::size_t i = 0; i < data.size(); i += 3) {
        const std::uint32_t b0 = data[i];
        const std::uint32_t b1 = (i + 1 < data.size()) ? data[i + 1] : 0;
        const std::uint32_t b2 = (i + 2 < data.size()) ? data[i + 2] : 0;
        const std::uint32_t triple = (b0 << 16) | (b1 << 8) | b2;
        out.push_back(kB64[(triple >> 18) & 0x3F]);
        out.push_back(kB64[(triple >> 12) & 0x3F]);
        out.push_back((i + 1 < data.size()) ? kB64[(triple >> 6) & 0x3F] : '=');
        out.push_back((i + 2 < data.size()) ? kB64[triple & 0x3F] : '=');
    }
    return out;
}

// Encode Frame (1/3/4 channels) into a standard 24-bit uncompressed BMP for stb_image/libmtmd.
std::vector<std::uint8_t> encode_bmp_24(const Frame& frame) {
    const std::size_t row_raw = static_cast<std::size_t>(frame.width) * 3ULL;
    const std::size_t row_padded = (row_raw + 3ULL) & ~3ULL;
    const std::size_t img_bytes = row_padded * static_cast<std::size_t>(frame.height);
    const std::size_t total_bytes = 54ULL + img_bytes;

    std::vector<std::uint8_t> bmp(total_bytes, 0);
    auto write_le32 = [&](std::size_t off, std::uint32_t v) {
        bmp[off] = static_cast<std::uint8_t>(v & 0xFFu);
        bmp[off + 1] = static_cast<std::uint8_t>((v >> 8) & 0xFFu);
        bmp[off + 2] = static_cast<std::uint8_t>((v >> 16) & 0xFFu);
        bmp[off + 3] = static_cast<std::uint8_t>((v >> 24) & 0xFFu);
    };
    auto write_le16 = [&](std::size_t off, std::uint16_t v) {
        bmp[off] = static_cast<std::uint8_t>(v & 0xFFu);
        bmp[off + 1] = static_cast<std::uint8_t>((v >> 8) & 0xFFu);
    };

    bmp[0] = 'B';
    bmp[1] = 'M';
    write_le32(2, static_cast<std::uint32_t>(total_bytes));
    write_le32(10, 54);
    write_le32(14, 40);
    write_le32(18, frame.width);
    write_le32(22, frame.height); // bottom-up rows
    write_le16(26, 1);
    write_le16(28, 24);
    write_le32(34, static_cast<std::uint32_t>(img_bytes));

    for (std::uint32_t y = 0; y < frame.height; ++y) {
        const std::uint32_t src_y = frame.height - 1 - y;
        std::uint8_t* dst_row = bmp.data() + 54 + static_cast<std::size_t>(y) * row_padded;
        for (std::uint32_t x = 0; x < frame.width; ++x) {
            const std::size_t src_idx =
                (static_cast<std::size_t>(src_y) * frame.width + x) * frame.channels;
            std::uint8_t r = 0, g = 0, b = 0;
            if (frame.channels == 1) {
                r = g = b = frame.pixels[src_idx];
            } else {
                r = frame.pixels[src_idx];
                g = frame.pixels[src_idx + 1];
                b = frame.pixels[src_idx + 2];
            }
            dst_row[x * 3 + 0] = b;
            dst_row[x * 3 + 1] = g;
            dst_row[x * 3 + 2] = r;
        }
    }
    return bmp;
}

Frame downscale_if_needed(const Frame& src, std::uint32_t max_dim) {
    if (max_dim == 0 || (src.width <= max_dim && src.height <= max_dim) ||
        src.width == 0 || src.height == 0 || src.channels == 0) {
        return src;
    }
    std::uint32_t dst_w = src.width;
    std::uint32_t dst_h = src.height;
    if (src.width >= src.height) {
        dst_w = max_dim;
        dst_h = std::max<std::uint32_t>(1, (src.height * max_dim) / src.width);
    } else {
        dst_h = max_dim;
        dst_w = std::max<std::uint32_t>(1, (src.width * max_dim) / src.height);
    }
    Frame out = src;
    out.width = dst_w;
    out.height = dst_h;
    out.pixels.resize(static_cast<std::size_t>(dst_w) * dst_h * src.channels);
    for (std::uint32_t y = 0; y < dst_h; ++y) {
        const std::uint32_t sy = (y * src.height) / dst_h;
        for (std::uint32_t x = 0; x < dst_w; ++x) {
            const std::uint32_t sx = (x * src.width) / dst_w;
            const std::size_t si = (static_cast<std::size_t>(sy) * src.width + sx) * src.channels;
            const std::size_t di = (static_cast<std::size_t>(y) * dst_w + x) * src.channels;
            for (std::uint32_t c = 0; c < src.channels; ++c) {
                out.pixels[di + c] = src.pixels[si + c];
            }
        }
    }
    return out;
}

bool parse_host_port(const std::string& endpoint, std::string& host, std::string& port) {
    if (endpoint.empty()) {
        return false;
    }
    for (unsigned char ch : endpoint) {
        if (ch <= 0x20 || ch == 0x7F) {
            return false; // Reject whitespace / CRLF / control characters
        }
    }
    std::string work = endpoint;
    if (work.rfind("https://", 0) == 0) {
        return false; // Plain HTTP client only
    }
    if (work.rfind("http://", 0) == 0) {
        work.erase(0, 7);
    }
    const auto slash = work.find('/');
    if (slash != std::string::npos) {
        work.erase(slash);
    }
    if (work.empty()) {
        return false;
    }

    if (work.front() == '[') {
        const auto close_br = work.find(']');
        if (close_br == std::string::npos || close_br + 2 >= work.size() || work[close_br + 1] != ':') {
            return false;
        }
        host = work.substr(1, close_br - 1);
        port = work.substr(close_br + 2);
    } else {
        const auto colon = work.rfind(':');
        if (colon == std::string::npos || colon == 0 || colon + 1 >= work.size()) {
            return false;
        }
        host = work.substr(0, colon);
        port = work.substr(colon + 1);
    }

    if (host.empty() || port.empty()) {
        return false;
    }
    char* end = nullptr;
    errno = 0;
    const long pnum = std::strtol(port.c_str(), &end, 10);
    if (end == port.c_str() || *end != '\0' || errno == ERANGE || pnum < 1 || pnum > 65535) {
        return false;
    }
    return true;
}

bool decode_chunked_body(const std::string& raw, std::string& decoded) {
    decoded.clear();
    std::size_t pos = 0;
    while (pos < raw.size()) {
        const auto line_end = raw.find("\r\n", pos);
        if (line_end == std::string::npos) {
            return false;
        }
        std::string size_str = raw.substr(pos, line_end - pos);
        const auto semi = size_str.find(';');
        if (semi != std::string::npos) {
            size_str.erase(semi);
        }
        char* end = nullptr;
        errno = 0;
        const unsigned long chunk_sz = std::strtoul(size_str.c_str(), &end, 16);
        if (end == size_str.c_str() || errno == ERANGE) {
            return false;
        }
        pos = line_end + 2;
        if (chunk_sz == 0) {
            return true;
        }
        if (pos + chunk_sz + 2 > raw.size()) {
            return false;
        }
        decoded.append(raw, pos, chunk_sz);
        pos += chunk_sz + 2;
    }
    return false;
}

// Parse JSON string literal starting at opening quote `pos`; advances `pos` past closing quote.
bool parse_json_string(const std::string& s, std::size_t& pos, std::string& out) {
    if (pos >= s.size() || s[pos] != '"') {
        return false;
    }
    ++pos;
    out.clear();
    while (pos < s.size()) {
        const char c = s[pos++];
        if (c == '"') {
            return true;
        }
        if (c == '\\') {
            if (pos >= s.size()) return false;
            const char esc = s[pos++];
            switch (esc) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'u': {
                    if (pos + 4 > s.size()) return false;
                    unsigned int cp = 0;
                    for (int k = 0; k < 4; ++k) {
                        const char h = s[pos++];
                        cp <<= 4;
                        if (h >= '0' && h <= '9') cp |= static_cast<unsigned int>(h - '0');
                        else if (h >= 'a' && h <= 'f') cp |= static_cast<unsigned int>(h - 'a' + 10);
                        else if (h >= 'A' && h <= 'F') cp |= static_cast<unsigned int>(h - 'A' + 10);
                        else return false;
                    }
                    if (cp < 0x80) {
                        out.push_back(static_cast<char>(cp));
                    } else if (cp < 0x800) {
                        out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
                        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
                    } else {
                        out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
                        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
                        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
                    }
                    break;
                }
                default: return false;
            }
        } else {
            out.push_back(c);
        }
    }
    return false;
}

bool extract_choice_message_content(const std::string& body, std::string& out) {
    // Navigate specifically to "choices" -> "message" -> "content": "..."
    std::size_t pos = body.find("\"choices\"");
    if (pos == std::string::npos) return false;
    pos = body.find("\"message\"", pos);
    if (pos == std::string::npos) return false;
    pos = body.find("\"content\"", pos);
    if (pos == std::string::npos) return false;
    pos = body.find(':', pos + 9);
    if (pos == std::string::npos) return false;
    ++pos;
    while (pos < body.size() && std::isspace(static_cast<unsigned char>(body[pos]))) {
        ++pos;
    }
    if (pos >= body.size() || body[pos] != '"') {
        return false; // e.g., null or malformed
    }
    return parse_json_string(body, pos, out);
}

bool extract_endpoint_path(const std::string& url, std::string& path_out) {
    path_out = "/v1/systemone";
    std::string work = url;
    if (work.rfind("http://", 0) == 0) work.erase(0, 7);
    const auto slash = work.find('/');
    if (slash != std::string::npos && slash + 1 <= work.size()) {
        path_out = work.substr(slash);
        if (path_out.empty()) path_out = "/v1/systemone";
    }
    return true;
}

bool query_adas_decision_endpoint(const std::string& endpoint,
                                  const std::string& scene_caption,
                                  VlmResult& out) {
    out.has_adas_triage = true;
    out.adas_triage_ok = false;
    out.pedestrian_hazard = true;
    out.brake_urgency = 1.0f;
    out.lane_action = "EMERGENCY_STOP";

#if !(defined(__unix__) || defined(__QNXNTO__))
    (void)endpoint; (void)scene_caption;
    out.decision_error = "DECISION_BRIDGE_UNSUPPORTED_OS";
    return false;
#else
    std::string host, port, path;
    if (!parse_host_port(endpoint, host, port)) {
        out.decision_error = "DECISION_ENDPOINT_INVALID";
        return false;
    }
    (void)extract_endpoint_path(endpoint, path);

    struct addrinfo hints {};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo* res = nullptr;
    if (getaddrinfo(host.c_str(), port.c_str(), &hints, &res) != 0 || !res) {
        out.decision_error = "DECISION_DNS_FAILED";
        return false;
    }
    int fd = -1;
    for (struct addrinfo* rp = res; rp != nullptr; rp = rp->ai_next) {
        fd = socket(rp->ai_family, rp->ai_socktype, rp->ai_protocol);
        if (fd < 0) continue;
        struct timeval tv {3, 0};
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
        if (connect(fd, rp->ai_addr, rp->ai_addrlen) == 0) break;
        ::close(fd);
        fd = -1;
    }
    freeaddrinfo(res);
    if (fd < 0) {
        out.decision_error = "DECISION_CONNECT_FAILED";
        return false;
    }

    const std::string json_body =
        "{\"model\":\"laya-latest\",\"state\":{\"camera_caption\":\"" + json_escape(scene_caption) + "\"},"
        "\"questions\":{"
        "\"pedestrian_hazard\":{\"type\":\"noul\",\"instructions\":\"Is there a pedestrian or collision hazard ahead?\"},"
        "\"brake_urgency\":{\"type\":\"score\",\"instructions\":\"Braking urgency 0 (none) to 3 (emergency)\",\"criteria\":[\"0\",\"1\",\"2\",\"3\"]},"
        "\"lane_action\":{\"type\":\"choice\",\"instructions\":\"Select driving action\",\"criteria\":[\"KEEP_LANE\",\"SLOW_DOWN\",\"BRAKE_YIELD\",\"EMERGENCY_STOP\"]}"
        "}}";

    std::ostringstream req_ss;
    req_ss << "POST " << path << " HTTP/1.1\r\n"
           << "Host: " << host << ":" << port << "\r\n"
           << "Content-Type: application/json\r\n"
           << "Content-Length: " << json_body.size() << "\r\n"
           << "Connection: close\r\n\r\n"
           << json_body;
    const std::string req_str = req_ss.str();

#ifdef MSG_NOSIGNAL
    const int sflags = MSG_NOSIGNAL;
#else
    const int sflags = 0;
#endif
    std::size_t off = 0;
    while (off < req_str.size()) {
        const ssize_t w = send(fd, req_str.data() + off, req_str.size() - off, sflags);
        if (w <= 0) {
            if (w < 0 && errno == EINTR) continue;
            ::close(fd);
            out.decision_error = "DECISION_SEND_FAILED";
            return false;
        }
        off += static_cast<std::size_t>(w);
    }

    std::string raw;
    char buf[4096];
    while (raw.size() < 65536) {
        const ssize_t r = recv(fd, buf, sizeof(buf), 0);
        if (r < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (r == 0) break;
        raw.append(buf, static_cast<std::size_t>(r));
    }
    ::close(fd);

    const auto hdr_end = raw.find("\r\n\r\n");
    if (hdr_end == std::string::npos) {
        out.decision_error = "DECISION_BAD_HTTP";
        return false;
    }
    const int code = std::atoi(raw.c_str() + raw.find(' ') + 1);
    if (code < 200 || code >= 300) {
        out.decision_error = "DECISION_HTTP_" + std::to_string(code);
        return false;
    }
    const std::string body = raw.substr(hdr_end + 4);
    if (body.find("\"ok\":true") == std::string::npos ||
        body.find("\"abstained\":false") == std::string::npos) {
        out.decision_error = "DECISION_ABSTAINED";
        return false;
    }

    const auto ped_p = body.find("\"pedestrian_hazard\"");
    if (ped_p != std::string::npos) {
        const auto n_p = body.find("\"noul\":", ped_p);
        if (n_p != std::string::npos) {
            out.pedestrian_hazard = (body.compare(n_p + 7, 5, "false") != 0);
        }
    }
    const auto brk_p = body.find("\"brake_urgency\"");
    if (brk_p != std::string::npos) {
        const auto e_p = body.find("\"expected_score\":", brk_p);
        if (e_p != std::string::npos) {
            out.brake_urgency = static_cast<float>(std::strtod(body.c_str() + e_p + 17, nullptr));
        }
    }
    const auto ln_p = body.find("\"lane_action\"");
    if (ln_p != std::string::npos) {
        auto c_p = body.find("\"choice\":", ln_p);
        if (c_p != std::string::npos) {
            c_p += 9;
            std::string chosen;
            if (parse_json_string(body, c_p, chosen) && !chosen.empty()) {
                out.lane_action = chosen;
            }
        }
    }
    out.adas_triage_ok = true;
    out.decision_error = "OK";
    return true;
#endif
}

bool query_llama_server(const std::string& endpoint,
                        const Frame& frame,
                        const std::string& user_prompt,
                        int max_tokens,
                        std::string& reply_out,
                        std::string& err_out) {
#if defined(__unix__) || defined(__QNXNTO__)
    std::signal(SIGPIPE, SIG_IGN);

    std::string host;
    std::string port;
    if (!parse_host_port(endpoint, host, port)) {
        err_out = "INVALID_ENDPOINT";
        return false;
    }

    auto open_socket = [&]() -> int {
        struct addrinfo hints {};
        hints.ai_family = AF_UNSPEC;
        hints.ai_socktype = SOCK_STREAM;
        struct addrinfo* res = nullptr;
        if (getaddrinfo(host.c_str(), port.c_str(), &hints, &res) != 0 || res == nullptr) {
            return -1;
        }
        int s = -1;
        for (struct addrinfo* p = res; p != nullptr; p = p->ai_next) {
            s = socket(p->ai_family, p->ai_socktype, p->ai_protocol);
            if (s < 0) continue;
            struct timeval rcv_tv {60, 0};
            struct timeval snd_tv {5, 0};
            setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &rcv_tv, sizeof(rcv_tv));
            setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &snd_tv, sizeof(snd_tv));
            if (connect(s, p->ai_addr, p->ai_addrlen) == 0) break;
            ::close(s);
            s = -1;
        }
        freeaddrinfo(res);
        return s;
    };

    const std::string b64_bmp = base64_encode(encode_bmp_24(frame));
    std::ostringstream json_ss;
    json_ss << "{\"messages\":[{\"role\":\"user\",\"content\":["
            << "{\"type\":\"image_url\",\"image_url\":{\"url\":\"data:image/bmp;base64,"
            << b64_bmp << "\"}},"
            << "{\"type\":\"text\",\"text\":\"" << json_escape(user_prompt) << "\"}"
            << "]}],\"max_tokens\":" << max_tokens << ",\"temperature\":0.1}";
    const std::string json_body = json_ss.str();

    std::ostringstream req_ss;
    req_ss << "POST /v1/chat/completions HTTP/1.1\r\n"
           << "Host: " << host << ":" << port << "\r\n"
           << "Content-Type: application/json\r\n"
           << "Content-Length: " << json_body.size() << "\r\n"
           << "Connection: keep-alive\r\n\r\n"
           << json_body;
    const std::string req_str = req_ss.str();

    static std::mutex pool_mtx;
    static std::string cached_ep;
    static int cached_fd = -1;
    std::lock_guard<std::mutex> pool_lk(pool_mtx);

    std::string raw_resp;
    for (int attempt = 0; attempt < 2; ++attempt) {
        if (cached_ep != endpoint || cached_fd < 0) {
            if (cached_fd >= 0) { ::close(cached_fd); cached_fd = -1; }
            cached_fd = open_socket();
            cached_ep = endpoint;
            if (cached_fd < 0) {
                err_out = "CONNECT_FAILED";
                return false;
            }
        }

        std::size_t total_sent = 0;
        bool send_ok = true;
        while (total_sent < req_str.size()) {
#ifdef MSG_NOSIGNAL
            const int flags = MSG_NOSIGNAL;
#else
            const int flags = 0;
#endif
            const ssize_t sent = send(cached_fd, req_str.data() + total_sent, req_str.size() - total_sent, flags);
            if (sent <= 0) {
                if (sent < 0 && errno == EINTR) continue;
                send_ok = false;
                break;
            }
            total_sent += static_cast<std::size_t>(sent);
        }
        if (!send_ok) {
            ::close(cached_fd);
            cached_fd = -1;
            continue;
        }

        raw_resp.clear();
        char buf[4096];
        bool hdrs_done = false;
        std::size_t expected_total = 0;
        bool is_chunked = false;
        bool server_close = false;
        bool recv_ok = true;
        for (;;) {
            const ssize_t n = recv(cached_fd, buf, sizeof(buf), 0);
            if (n < 0) {
                if (errno == EINTR) continue;
                recv_ok = false;
                break;
            }
            if (n == 0) {
                server_close = true;
                break;
            }
            if (raw_resp.size() + static_cast<std::size_t>(n) > kMaxHttpResponseBytes) {
                ::close(cached_fd);
                cached_fd = -1;
                err_out = "RESPONSE_TOO_LARGE";
                return false;
            }
            raw_resp.append(buf, static_cast<std::size_t>(n));
            if (!hdrs_done) {
                const auto hend = raw_resp.find("\r\n\r\n");
                if (hend != std::string::npos) {
                    hdrs_done = true;
                    std::string lh = raw_resp.substr(0, hend);
                    std::transform(lh.begin(), lh.end(), lh.begin(),
                                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
                    server_close = (lh.find("connection: close") != std::string::npos);
                    is_chunked = (lh.find("transfer-encoding: chunked") != std::string::npos);
                    const auto clp = lh.find("content-length:");
                    if (clp != std::string::npos) {
                        const unsigned long cl = std::strtoul(lh.c_str() + clp + 15, nullptr, 10);
                        expected_total = hend + 4 + static_cast<std::size_t>(cl);
                    }
                }
            }
            if (hdrs_done && expected_total > 0 && raw_resp.size() >= expected_total) break;
            if (hdrs_done && is_chunked && raw_resp.find("\r\n0\r\n\r\n") != std::string::npos) break;
        }

        if (!recv_ok || raw_resp.empty()) {
            ::close(cached_fd);
            cached_fd = -1;
            continue;
        }
        if (server_close) {
            ::close(cached_fd);
            cached_fd = -1;
        }
        break;
    }

    if (raw_resp.empty()) {
        err_out = "RECV_ERROR";
        return false;
    }

    const std::size_t hdr_end = raw_resp.find("\r\n\r\n");
    if (hdr_end == std::string::npos) {
        err_out = "MALFORMED_HTTP_RESPONSE";
        return false;
    }
    const std::string headers = raw_resp.substr(0, hdr_end);
    const std::size_t first_eol = headers.find("\r\n");
    const std::string status_line = (first_eol == std::string::npos) ? headers : headers.substr(0, first_eol);
    if (status_line.rfind("HTTP/1.", 0) != 0 || status_line.find(" 200") == std::string::npos) {
        err_out = "HTTP_NON_200";
        return false;
    }

    std::string body = raw_resp.substr(hdr_end + 4);
    std::string lower_hdrs = headers;
    std::transform(lower_hdrs.begin(), lower_hdrs.end(), lower_hdrs.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    if (lower_hdrs.find("transfer-encoding: chunked") != std::string::npos) {
        std::string unchunked;
        if (!decode_chunked_body(body, unchunked)) {
            err_out = "BAD_CHUNKED_BODY";
            return false;
        }
        body = std::move(unchunked);
    }

    if (!extract_choice_message_content(body, reply_out) || reply_out.empty()) {
        err_out = "BAD_JSON_CONTENT";
        return false;
    }
    return true;
#else
    (void)endpoint;
    (void)frame;
    (void)user_prompt;
    (void)max_tokens;
    (void)reply_out;
    err_out = "UNSUPPORTED_NON_POSIX_SOCKET";
    return false;
#endif
}

} // namespace

bool VlmPipeline::health_check() const {
    if (!initialized_ || config_.server_endpoint.empty()) {
        return false;
    }
#if defined(__unix__) || defined(__QNXNTO__)
    std::string host;
    std::string port;
    if (!parse_host_port(config_.server_endpoint, host, port)) return false;

    struct addrinfo hints {};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo* res = nullptr;
    if (getaddrinfo(host.c_str(), port.c_str(), &hints, &res) != 0 || !res) return false;
    int fd = -1;
    for (struct addrinfo* p = res; p != nullptr; p = p->ai_next) {
        fd = socket(p->ai_family, p->ai_socktype, p->ai_protocol);
        if (fd < 0) continue;
        struct timeval tv {3, 0};
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
        if (connect(fd, p->ai_addr, p->ai_addrlen) == 0) break;
        ::close(fd);
        fd = -1;
    }
    freeaddrinfo(res);
    if (fd < 0) return false;

    std::ostringstream req;
    req << "GET /health HTTP/1.1\r\nHost: " << host << ":" << port << "\r\nConnection: close\r\n\r\n";
    const std::string req_s = req.str();
#ifdef MSG_NOSIGNAL
    const ssize_t w = send(fd, req_s.data(), req_s.size(), MSG_NOSIGNAL);
#else
    const ssize_t w = send(fd, req_s.data(), req_s.size(), 0);
#endif
    char buf[512];
    const ssize_t r = (w > 0) ? recv(fd, buf, sizeof(buf) - 1, 0) : -1;
    ::close(fd);
    if (r <= 0) return false;
    buf[r] = '\0';
    return std::string(buf).find(" 200 ") != std::string::npos;
#else
    return false;
#endif
}

bool VlmPipeline::init(const VlmConfig& config) {
    if (config.n_threads <= 0 || config.max_tokens <= 0) {
        initialized_ = false;
        return false;
    }
    if (config.server_endpoint.empty() && !config.allow_offline_stub) {
        initialized_ = false;
        return false;
    }
    if (!config.server_endpoint.empty()) {
        std::string host;
        std::string port;
        if (!parse_host_port(config.server_endpoint, host, port)) {
            initialized_ = false;
            return false;
        }
    }
    if (!config.decision_endpoint.empty()) {
        std::string host;
        std::string port;
        if (!parse_host_port(config.decision_endpoint, host, port)) {
            initialized_ = false;
            return false;
        }
    }
    config_ = config;
    initialized_ = true;
    return true;
}

VlmResult VlmPipeline::process_frame(const Frame& frame, const std::string& prompt) {
    VlmResult res;
    res.frame_id = frame.frame_id;
    res.ok = false;
    res.confidence = 0.0f;

    if (!initialized_ || frame.width == 0 || frame.height == 0 ||
        (frame.channels != 1 && frame.channels != 3 && frame.channels != 4) ||
        frame.pixels.empty()) {
        res.caption = "INVALID_FRAME_OR_UNINITIALIZED";
        return res;
    }

    const std::size_t w = static_cast<std::size_t>(frame.width);
    const std::size_t h = static_cast<std::size_t>(frame.height);
    const std::size_t c = static_cast<std::size_t>(frame.channels);
    if (w > std::numeric_limits<std::size_t>::max() / h ||
        (w * h) > std::numeric_limits<std::size_t>::max() / c) {
        res.caption = "FRAME_DIM_OVERFLOW";
        return res;
    }
    const std::size_t expected_bytes = w * h * c;
    if (expected_bytes > kMaxFrameBytes || frame.pixels.size() != expected_bytes) {
        res.caption = "FRAME_BUFFER_SIZE_MISMATCH";
        return res;
    }

    // TIMING_CAVEAT: QEMU timing is relative only — not hardware-grade
    const auto t0 = std::chrono::steady_clock::now();

    if (!config_.server_endpoint.empty()) {
        const Frame prepared = downscale_if_needed(frame, config_.max_image_dim);
        std::string live_reply;
        std::string err_reason;
        if (!query_llama_server(config_.server_endpoint, prepared, prompt,
                                config_.max_tokens, live_reply, err_reason)) {
            res.ok = false;
            res.caption = "VLM_SERVER_ERROR:" + err_reason;
            const auto t1 = std::chrono::steady_clock::now();
            res.latency_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
            return res;
        }
        res.caption = std::move(live_reply);
        res.confidence = 1.0f;
        res.ok = true;
    } else if (config_.allow_offline_stub) {
        const std::uint64_t sum = std::accumulate(frame.pixels.begin(), frame.pixels.end(), std::uint64_t{0});
        const double mean_intensity = static_cast<double>(sum) / static_cast<double>(frame.pixels.size());
        const char* scene_tag = (mean_intensity < 64.0)    ? "low_light_corridor"
                                : (mean_intensity < 160.0) ? "nominal_workspace"
                                                           : "high_glare_zone";
        std::ostringstream oss;
        oss << "[" << prompt << "] frame=" << frame.frame_id
            << " res=" << frame.width << "x" << frame.height
            << " scene=" << scene_tag
            << " mean_luma=" << static_cast<int>(mean_intensity);
        res.caption = oss.str();
        res.confidence = 0.0f; // Offline stub never fabricates model confidence
        res.ok = true;
    } else {
        res.caption = "NO_VLM_BACKEND_CONFIGURED";
        res.ok = false;
    }

    if (res.ok && !config_.decision_endpoint.empty()) {
        (void)query_adas_decision_endpoint(config_.decision_endpoint, res.caption, res);
    }

    const auto t1 = std::chrono::steady_clock::now();
    res.latency_ms = std::chrono::duration<double, std::milli>(t1 - t0).count();
    return res;
}

} // namespace vlm
