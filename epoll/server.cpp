/* ============================================================================
 * ASYNCHRONOUS EPOLL SERVER (Event Loop Architecture)
 * * * Flow of execution:
 * 1. Sets up the standard TCP listening socket (socket, bind, listen).
 * 2. Creates an `epoll` instance (a highly efficient Linux mechanism for 
 * monitoring multiple file descriptors).
 * 3. Registers the main listening socket with `epoll` to watch for incoming 
 * connections (EPOLLIN).
 * 4. Enters the Event Loop:
 * a) `epoll_wait` puts the server to sleep until at least one socket 
 * (either the server socket or a client socket) is ready to be read.
 * b) Loops through all the "ready" events.
 * c) If the ready socket is the MAIN SERVER SOCKET: It means a new client 
 * is connecting. We accept them and add their new socket to `epoll`.
 * d) If the ready socket is a CLIENT SOCKET: It means an existing client 
 * sent us data. We read it, echo it back, or close the connection if 
 * they disconnected.
 * * * Why this is powerful: One single thread can handle thousands of clients 
 * concurrently without waiting on any individual client to send data.
 * ============================================================================ */

#include <sys/epoll.h>  // Core epoll functions (epoll_create1, epoll_ctl, epoll_wait)
#include <iostream>
#include <bits/stdc++.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <netinet/in.h> // AF_INET, sockaddr_in
#include <arpa/inet.h>  // inet_addr(), inet_pton(), etc.
#include <unistd.h>
#include <thread>
using namespace std;

int main()
{
    // 1. CREATE THE LISTENING SOCKET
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

    // 2. INITIALIZE EPOLL
    // epoll_create1(0) creates the epoll instance and returns a file descriptor (epfd) 
    // that we use to refer to it in subsequent epoll calls.
    int epfd = epoll_create1(0);

    if (epfd == -1)
    {
        perror("epoll_create1");
        return 1;
    }
    cout << "Waiting for a client..." << endl;

    // 3. REGISTER THE SERVER SOCKET WITH EPOLL
    epoll_event ev{};
    ev.events = EPOLLIN; // Tell epoll we want to know when data comes IN (new connection)
    ev.data.fd = sock;   // Store the server socket descriptor in the event

    // epoll_ctl (Control): Adds (EPOLL_CTL_ADD) our socket to the epoll watch list
    epoll_ctl(
        epfd,
        EPOLL_CTL_ADD,
        sock,
        &ev);

    // Array to hold the events that are ready when epoll_wait wakes up
    epoll_event events[10];

    // 4. THE EVENT LOOP
    while (true)
    {
        // epoll_wait blocks the thread until at least one registered socket has an event.
        // It returns the number of ready file descriptors.
        // -1 timeout means it will wait indefinitely.
        int ready = epoll_wait(
            epfd,
            events,
            10, // Maximum number of events to process at once
            -1);
            
        // Loop through all the sockets that just triggered an event
        for (int i = 0; i < ready; i++)
        {
            cout << "Event on fd: " << events[i].data.fd << endl;
            
            // a) NEW CONNECTION: The event happened on the main listening socket
            if (events[i].data.fd == sock)
            {
                sockaddr_in clientAddr{};
                socklen_t len = sizeof(clientAddr);

                // Accept the new client (this won't block because epoll just told us they are ready)
                int clientSock = accept(
                    sock,
                    (sockaddr *)&clientAddr,
                    &len);

                // Register this BRAND NEW client socket with epoll so we can watch it for data
                epoll_event clientEvent{};
                clientEvent.events = EPOLLIN; // Watch for incoming data from this client
                clientEvent.data.fd = clientSock;

                if (epoll_ctl(epfd,
                              EPOLL_CTL_ADD,
                              clientSock,
                              &clientEvent) == -1)
                {
                    perror("epoll_ctl");
                }

                cout << "Accepted new connection on fd: " << clientSock << endl;
            }
            // b) EXISTING CLIENT DATA: The event happened on an already connected client socket
            else
            {
                char buffer[1024];

                cout << "Reading from fd " << events[i].data.fd << endl;
                
                // Read the data (again, won't block because epoll says data is here)
                int bytes = recv(events[i].data.fd,
                                 buffer,
                                 sizeof(buffer) - 1,
                                 0);
                cout << "bytes received = " << bytes << endl;

                if (bytes > 0)
                {
                    // Successfully read data
                    buffer[bytes] = '\0';
                    cout << "Message: " << buffer << endl;

                    // Echo it back to the client
                    int n = send(events[i].data.fd,
                                 buffer,
                                 bytes,
                                 0);

                    cout << "bytes sent = " << n << endl;
                }
                else if (bytes == 0)
                {
                    // bytes == 0 means the client intentionally closed the connection
                    cout << "Client disconnected\n";
                    
                    // IMPORTANT: Tell epoll to stop watching this file descriptor
                    epoll_ctl(epfd,
                              EPOLL_CTL_DEL,
                              events[i].data.fd,
                              nullptr);

                    // Actually close the socket to free OS resources
                    close(events[i].data.fd);
                }
                else if (bytes < 0)
                {
                    // bytes < 0 means an unexpected error occurred (e.g., connection reset)
                    perror("recv");
                    
                    // Stop watching and close just like a normal disconnect
                    epoll_ctl(epfd, EPOLL_CTL_DEL, events[i].data.fd, nullptr);
                    close(events[i].data.fd);
                }
            }
        }
    }
}