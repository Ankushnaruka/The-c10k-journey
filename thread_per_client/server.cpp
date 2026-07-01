/* ============================================================================
 * MULTI-THREADED CHAT SERVER
 * - Uses a "Thread-per-Connection" model.
 * - Maintains a global set of active client sockets.
 * - When one client sends a message, it is broadcasted to ALL connected clients.
 * ============================================================================ */

#include <iostream>
#include <string>
#include <unordered_set>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <thread>
#include <mutex>

using namespace std;

// Global state to keep track of all connected clients
mutex m;
unordered_set<int> clients;

void handleClient(int clientSock)
{
    char buffer[1024];

    while (true)
    {
        // 1. Read data from this specific client
        int bytes = recv(clientSock, buffer, sizeof(buffer) - 1, 0);

        // 2. Handle graceful and ungraceful disconnections
        if (bytes <= 0)
        {
            cout << "Client " << clientSock << " disconnected\n";
            break; // Break the loop to clean up and exit the thread
        }

        buffer[bytes] = '\0';
        
        // Format the message so everyone knows who sent it
        string str = to_string(clientSock) + ": " + buffer + "\n";

        cout << "Thread " << this_thread::get_id() << " received: " << str;

        unordered_set<int> snapshot;

        // 3. Thread-Safe Snapshot
        // We lock the mutex ONLY long enough to copy the list of clients.
        // This prevents the whole server from freezing while we iterate and send.
        {
            lock_guard<mutex> guard(m);
            snapshot = clients;
        }

        // 4. Broadcast the message to everyone
        for (auto sock : snapshot)
        {
            // CRITICAL FIX: MSG_NOSIGNAL prevents the server from crashing (SIGPIPE) 
            // if we try to send to a client that disconnected a microsecond ago.
            send(sock, str.c_str(), str.size(), MSG_NOSIGNAL);
        }
    }

    // 5. Cleanup upon exit
    // Removed explicit m.lock()/m.unlock() in favor of exception-safe lock_guard
    {
        lock_guard<mutex> guard(m);
        clients.erase(clientSock);
    }
    
    close(clientSock);
}

int main()
{
    int sock = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(8080);
    addr.sin_addr.s_addr = INADDR_ANY;

    if (sock == -1)
    {
        perror("socket");
        return 1;
    }

    // SO_REUSEADDR is highly recommended so you don't get "Address already in use" errors during testing
    int opt = 1;
    setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    if (bind(sock, (sockaddr *)&addr, sizeof(addr)) == -1)
    {
        perror("bind");
        close(sock);
        return 1;
    }

    if (listen(sock, 5) == -1)
    {
        perror("listen");
        close(sock);
        return 1;
    }

    cout << "Chat Server running! Waiting for clients..." << endl;

    while (true)
    {
        sockaddr_in clientAddr{};
        socklen_t clientSize = sizeof(clientAddr);

        // Block until a new client connects
        int clientSock = accept(sock, (sockaddr *)&clientAddr, &clientSize);

        if (clientSock == -1)
        {
            perror("accept");
            continue;
        }

        // Add the new client to our global list safely
        {
            lock_guard<mutex> guard(m);
            clients.insert(clientSock);
        }
        
        cout << "Client connected from " << inet_ntoa(clientAddr.sin_addr) 
             << " assigned fd " << clientSock << endl;

        // Spawn a new thread to handle this client independently
        thread t(handleClient, clientSock);
        
        // Detach the thread so it runs in the background and cleans up its own memory when finished
        t.detach();
    }
}