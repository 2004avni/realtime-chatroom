#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <sqlite3.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace {
constexpr int kPort = 8080;
constexpr std::size_t kMaxBody = 16 * 1024;
sqlite3* g_db = nullptr;
std::mutex g_db_mutex;

struct Subscriber {
    SOCKET socket = INVALID_SOCKET;
    std::string room;
    std::mutex send_mutex;
    std::atomic<bool> active{true};
};
std::mutex g_subscribers_mutex;
std::unordered_map<std::string, std::vector<std::shared_ptr<Subscriber>>> g_subscribers;

struct Request {
    std::string method;
    std::string target;
    std::string body;
};

std::string lower(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return value;
}

std::string urlDecode(const std::string& value) {
    std::string out;
    for (std::size_t i = 0; i < value.size(); ++i) {
        if (value[i] == '%' && i + 2 < value.size()) {
            char* end = nullptr;
            const auto code = std::strtol(value.substr(i + 1, 2).c_str(), &end, 16);
            if (end && *end == '\0') { out.push_back(static_cast<char>(code)); i += 2; continue; }
        }
        out.push_back(value[i] == '+' ? ' ' : value[i]);
    }
    return out;
}

std::string queryValue(const std::string& target, const std::string& key) {
    const auto question = target.find('?');
    if (question == std::string::npos) return {};
    std::istringstream parts(target.substr(question + 1));
    std::string item;
    while (std::getline(parts, item, '&')) {
        const auto equals = item.find('=');
        if (urlDecode(item.substr(0, equals)) == key) return equals == std::string::npos ? "" : urlDecode(item.substr(equals + 1));
    }
    return {};
}

std::string cleanRoom(std::string value) {
    std::string out;
    for (unsigned char c : value) {
        if (std::isalnum(c) || c == '_' || c == '-') out.push_back(static_cast<char>(std::tolower(c)));
        if (out.size() >= 48) break;
    }
    return out.empty() ? "general" : out;
}

std::string jsonEscape(const std::string& value) {
    std::ostringstream out;
    for (unsigned char c : value) {
        switch (c) {
            case '"': out << "\\\""; break;
            case '\\': out << "\\\\"; break;
            case '\b': out << "\\b"; break;
            case '\f': out << "\\f"; break;
            case '\n': out << "\\n"; break;
            case '\r': out << "\\r"; break;
            case '\t': out << "\\t"; break;
            default: if (c < 0x20) out << ' '; else out << static_cast<char>(c);
        }
    }
    return out.str();
}

std::string jsonString(const std::string& json, const std::string& key) {
    const std::string needle = "\"" + key + "\"";
    auto pos = json.find(needle);
    if (pos == std::string::npos || (pos = json.find(':', pos + needle.size())) == std::string::npos) return {};
    ++pos;
    while (pos < json.size() && std::isspace(static_cast<unsigned char>(json[pos]))) ++pos;
    if (pos >= json.size() || json[pos++] != '"') return {};
    std::string out;
    while (pos < json.size()) {
        char c = json[pos++];
        if (c == '"') break;
        if (c == '\\' && pos < json.size()) {
            c = json[pos++];
            switch (c) {
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                default: out.push_back(c); break;
            }
        } else out.push_back(c);
    }
    return out;
}

bool sendAll(SOCKET socket, const std::string& data) {
    std::size_t sent = 0;
    while (sent < data.size()) {
        const int count = send(socket, data.data() + sent, static_cast<int>(data.size() - sent), 0);
        if (count <= 0) return false;
        sent += static_cast<std::size_t>(count);
    }
    return true;
}

void respond(SOCKET socket, int code, const std::string& reason, const std::string& type, const std::string& body) {
    std::ostringstream header;
    header << "HTTP/1.1 " << code << ' ' << reason << "\r\n"
           << "Content-Type: " << type << "; charset=utf-8\r\n"
           << "Content-Length: " << body.size() << "\r\n"
           << "Cache-Control: no-store\r\n"
           << "Connection: close\r\n\r\n";
    sendAll(socket, header.str() + body);
}

bool readRequest(SOCKET socket, Request& request) {
    std::string data;
    char buffer[4096];
    std::size_t header_end = std::string::npos;
    while ((header_end = data.find("\r\n\r\n")) == std::string::npos) {
        const int count = recv(socket, buffer, sizeof(buffer), 0);
        if (count <= 0 || data.size() + count > 65536) return false;
        data.append(buffer, count);
    }
    std::istringstream headers(data.substr(0, header_end));
    headers >> request.method >> request.target;
    std::string line;
    std::getline(headers, line);
    std::size_t content_length = 0;
    while (std::getline(headers, line)) {
        const auto colon = line.find(':');
        if (colon != std::string::npos && lower(line.substr(0, colon)) == "content-length") {
            try { content_length = std::stoul(line.substr(colon + 1)); } catch (...) { return false; }
        }
    }
    if (content_length > kMaxBody) return false;
    const auto body_start = header_end + 4;
    while (data.size() - body_start < content_length) {
        const int count = recv(socket, buffer, sizeof(buffer), 0);
        if (count <= 0) return false;
        data.append(buffer, count);
    }
    request.body = data.substr(body_start, content_length);
    return !request.method.empty() && !request.target.empty();
}

bool initDatabase() {
    if (sqlite3_open("chatroom.db", &g_db) != SQLITE_OK) {
        std::cerr << "Could not open SQLite database: " << (g_db ? sqlite3_errmsg(g_db) : "unknown error") << '\n';
        return false;
    }
    const char* sql = "CREATE TABLE IF NOT EXISTS messages ("
                      "id INTEGER PRIMARY KEY AUTOINCREMENT,"
                      "room TEXT NOT NULL, username TEXT NOT NULL, message TEXT NOT NULL,"
                      "created_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%d %H:%M:%S','now')));"
                      "CREATE INDEX IF NOT EXISTS idx_messages_room_id ON messages(room, id);";
    char* error = nullptr;
    if (sqlite3_exec(g_db, sql, nullptr, nullptr, &error) != SQLITE_OK) {
        std::cerr << "Could not initialize SQLite: " << (error ? error : "unknown error") << '\n';
        sqlite3_free(error);
        return false;
    }
    return true;
}

std::string messageJson(sqlite3_stmt* statement) {
    std::ostringstream out;
    out << "{\"id\":" << sqlite3_column_int64(statement, 0)
        << ",\"username\":\"" << jsonEscape(reinterpret_cast<const char*>(sqlite3_column_text(statement, 1)))
        << "\",\"text\":\"" << jsonEscape(reinterpret_cast<const char*>(sqlite3_column_text(statement, 2)))
        << "\",\"created_at\":\"" << jsonEscape(reinterpret_cast<const char*>(sqlite3_column_text(statement, 3))) << "\"}";
    return out.str();
}

std::string loadMessages(const std::string& room) {
    std::lock_guard<std::mutex> lock(g_db_mutex);
    sqlite3_stmt* statement = nullptr;
    const char* sql = "SELECT id, username, message, created_at FROM (SELECT id, username, message, created_at FROM messages WHERE room=? ORDER BY id DESC LIMIT 100) ORDER BY id ASC";
    if (sqlite3_prepare_v2(g_db, sql, -1, &statement, nullptr) != SQLITE_OK) return "[]";
    sqlite3_bind_text(statement, 1, room.c_str(), -1, SQLITE_TRANSIENT);
    std::string result = "[";
    bool first = true;
    while (sqlite3_step(statement) == SQLITE_ROW) {
        if (!first) result += ',';
        first = false;
        result += messageJson(statement);
    }
    sqlite3_finalize(statement);
    return result + "]";
}

bool storeMessage(const std::string& room, const std::string& username, const std::string& text, std::string& json) {
    std::lock_guard<std::mutex> lock(g_db_mutex);
    sqlite3_stmt* statement = nullptr;
    const char* sql = "INSERT INTO messages(room, username, message) VALUES(?, ?, ?)";
    if (sqlite3_prepare_v2(g_db, sql, -1, &statement, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_text(statement, 1, room.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(statement, 2, username.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(statement, 3, text.c_str(), -1, SQLITE_TRANSIENT);
    const bool saved = sqlite3_step(statement) == SQLITE_DONE;
    sqlite3_finalize(statement);
    if (!saved) return false;
    const auto id = sqlite3_last_insert_rowid(g_db);
    sqlite3_stmt* read = nullptr;
    if (sqlite3_prepare_v2(g_db, "SELECT id, username, message, created_at FROM messages WHERE id=?", -1, &read, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_int64(read, 1, id);
    if (sqlite3_step(read) == SQLITE_ROW) json = messageJson(read);
    sqlite3_finalize(read);
    return !json.empty();
}

void broadcast(const std::string& room, const std::string& message) {
    std::vector<std::shared_ptr<Subscriber>> recipients;
    {
        std::lock_guard<std::mutex> lock(g_subscribers_mutex);
        auto& list = g_subscribers[room];
        list.erase(std::remove_if(list.begin(), list.end(), [](const auto& item) { return !item->active.load(); }), list.end());
        recipients = list;
    }
    const std::string event = "event: message\ndata: " + message + "\n\n";
    for (const auto& subscriber : recipients) {
        std::lock_guard<std::mutex> lock(subscriber->send_mutex);
        if (subscriber->active && !sendAll(subscriber->socket, event)) subscriber->active = false;
    }
}

void streamEvents(SOCKET socket, const std::string& room) {
    auto subscriber = std::make_shared<Subscriber>();
    subscriber->socket = socket;
    subscriber->room = room;
    {
        std::lock_guard<std::mutex> lock(g_subscribers_mutex);
        g_subscribers[room].push_back(subscriber);
    }
    const std::string headers = "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream; charset=utf-8\r\nCache-Control: no-cache\r\nConnection: keep-alive\r\nX-Accel-Buffering: no\r\n\r\n: connected\n\n";
    if (!sendAll(socket, headers)) subscriber->active = false;
    while (subscriber->active) {
        fd_set readable;
        FD_ZERO(&readable);
        FD_SET(socket, &readable);
        timeval timeout{15, 0};
        const int ready = select(0, &readable, nullptr, nullptr, &timeout);
        if (ready > 0 && FD_ISSET(socket, &readable)) {
            char buffer[256];
            const int count = recv(socket, buffer, sizeof(buffer), 0);
            if (count <= 0) subscriber->active = false;
        } else if (ready == SOCKET_ERROR) subscriber->active = false;
        else {
            std::lock_guard<std::mutex> lock(subscriber->send_mutex);
            if (!sendAll(socket, ": keep-alive\n\n")) subscriber->active = false;
        }
    }
    {
        std::lock_guard<std::mutex> lock(g_subscribers_mutex);
        auto& list = g_subscribers[room];
        list.erase(std::remove(list.begin(), list.end(), subscriber), list.end());
    }
    shutdown(socket, SD_BOTH);
    closesocket(socket);
}

void serveStatic(SOCKET socket, const std::string& path) {
    std::string relative = path == "/" ? "index.html" : path.substr(1);
    if (relative.find("..") != std::string::npos || relative.find('\\') != std::string::npos) {
        respond(socket, 400, "Bad Request", "text/plain", "Invalid path"); return;
    }
    std::filesystem::path file = std::filesystem::path("public") / relative;
    if (!std::filesystem::exists(file)) file = std::filesystem::path("build") / "public" / relative;
    std::ifstream input(file, std::ios::binary);
    if (!input) { respond(socket, 404, "Not Found", "text/plain", "Not found"); return; }
    std::ostringstream content;
    content << input.rdbuf();
    const auto extension = file.extension().string();
    const std::string type = extension == ".css" ? "text/css" : extension == ".js" ? "application/javascript" : "text/html";
    respond(socket, 200, "OK", type, content.str());
}

void handleClient(SOCKET socket) {
    Request request;
    if (!readRequest(socket, request)) { closesocket(socket); return; }
    const auto question = request.target.find('?');
    const std::string path = request.target.substr(0, question);
    if (request.method == "GET" && path == "/events") {
        streamEvents(socket, cleanRoom(queryValue(request.target, "room")));
        return;
    }
    if (request.method == "GET" && path == "/api/messages") {
        respond(socket, 200, "OK", "application/json", loadMessages(cleanRoom(queryValue(request.target, "room"))));
    } else if (request.method == "POST" && path == "/api/messages") {
        const auto room = cleanRoom(jsonString(request.body, "room"));
        auto username = jsonString(request.body, "username");
        auto text = jsonString(request.body, "text");
        if (username.empty()) username = "Guest";
        if (username.size() > 32) username.resize(32);
        if (text.empty() || text.size() > 1000) {
            respond(socket, 400, "Bad Request", "application/json", "{\"error\":\"Message must contain 1 to 1000 characters\"}");
        } else {
            std::string json;
            if (!storeMessage(room, username, text, json)) respond(socket, 500, "Internal Server Error", "application/json", "{\"error\":\"Could not save message\"}");
            else { broadcast(room, json); respond(socket, 201, "Created", "application/json", json); }
        }
    } else if (request.method == "GET") {
        serveStatic(socket, path);
    } else {
        respond(socket, 405, "Method Not Allowed", "text/plain", "Method not allowed");
    }
    shutdown(socket, SD_BOTH);
    closesocket(socket);
}
} // namespace

int main() {
    if (!initDatabase()) { if (g_db) sqlite3_close(g_db); return 1; }
    WSADATA data{};
    if (WSAStartup(MAKEWORD(2, 2), &data) != 0) { std::cerr << "Could not start Winsock.\n"; sqlite3_close(g_db); return 1; }
    SOCKET server = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (server == INVALID_SOCKET) { std::cerr << "Could not create server socket.\n"; WSACleanup(); sqlite3_close(g_db); return 1; }
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(kPort);
    address.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(server, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == SOCKET_ERROR || listen(server, SOMAXCONN) == SOCKET_ERROR) {
        std::cerr << "Could not listen on port " << kPort << ". Is it already in use?\n";
        closesocket(server); WSACleanup(); sqlite3_close(g_db); return 1;
    }
    std::cout << "Realtime Chatroom is running at http://localhost:" << kPort << "\nPress Ctrl+C to stop.\n";
    while (true) {
        SOCKET client = accept(server, nullptr, nullptr);
        if (client == INVALID_SOCKET) continue;
        std::thread(handleClient, client).detach();
    }
}
