# Realtime Chatroom

A small client-server chat app with a C++17 HTTP/SSE server, an HTML/CSS/JavaScript browser UI, and SQLite message storage. Server-Sent Events deliver new messages to open browser clients as soon as they are posted; REST endpoints load history and send messages.

## Requirements

- Windows 10/11
- Visual Studio 2022 C++ build tools
- CMake 3.21+
- vcpkg with the `VCPKG_ROOT` environment variable set

## Build and run (PowerShell)

From this folder:

```powershell
cmake -S . -B build -DCMAKE_TOOLCHAIN_FILE="$env:VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake"
cmake --build build --config Release
.
build\Release\chatroom-server.exe
```

Open <http://localhost:8080> in a browser. The server creates `chatroom.db` in its working directory and saves messages there. Stop it with Ctrl+C.

If you do not use vcpkg, install SQLite development files and configure CMake so `find_package(SQLite3)` can locate them.

## Features

- Join a named room with a display name.
- Send and receive messages in real time across connected browsers.
- Load the most recent 100 messages from SQLite when joining or refreshing.
- Responsive layout and readable connection status.
- Basic input limits and HTML escaping in the browser.

## HTTP API

- `GET /api/messages?room=general` — return recent room history as JSON.
- `POST /api/messages` — JSON body `{ "room": "general", "username": "Avni", "text": "Hello" }`.
- `GET /events?room=general` — Server-Sent Events stream for new room messages.

The server listens on all network interfaces at port 8080. For local development, use `localhost`; before exposing it to a network, add authentication, TLS, rate limits, and stronger input validation.
