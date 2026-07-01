/* ============================================================================
 * HIGH-PERFORMANCE SERVER (Epoll Edge-Triggered + Thread Pool)
 * * CORE CONCEPTS ADDED IN THIS VERSION:
 * 1. O_NONBLOCK (Non-Blocking Sockets): 
 * Standard sockets pause (block) the thread if you try to read empty data 
 * or accept a client that isn't there. Non-blocking sockets immediately 
 * return an error code (EAGAIN or EWOULDBLOCK) instead of pausing.
 * * 2. EPOLLET (Edge-Triggered Mode):
 * Epoll will only notify us ONCE when a new event happens. Because of this,
 * when we are notified, we MUST loop and read/accept until the socket is 
 * completely drained (until we hit EAGAIN). If we don't, the leftover data 
 * will sit there forever, and epoll won't notify us again.
 * ============================================================================ */

#include <sys/epoll.h>
#include <iostream>
#include <vector>
#include <queue>
#include <mutex>
#include <condition_variable>
#include <sys/socket.h>
#include <sys/types.h>
#include <netinet/in.h> // AF_INET, sockaddr_in
#include <arpa/inet.h>  // inet_addr(), inet_pton(), etc.
#include <unistd.h>
#include <thread>
#include <fcntl.h>
#include <cstring>

using namespace std;

// ==========================================
// UTILITY: Makes a file descriptor non-blocking
// ==========================================
void makeNonBlocking(int fd)
{
    // 1. Get the current flags of the socket
    int flags = fcntl(fd, F_GETFL, 0);
    // 2. Set the flags again, but add the O_NONBLOCK flag using bitwise OR
    fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

// ==========================================
// THREAD POOL (The Workers)
// ==========================================
struct Task
{
    int clientSocket;
    std::string request; // we should add here pointer to function serving the command but for now this
};

class ThreadPool
{
private:
    vector<thread> workers;
    queue<Task> tasks;
    mutex m;
    condition_variable cv;

public:
    ThreadPool(int n)
    {
        for (int i = 0; i < n; i++)
        {
            workers.emplace_back(&ThreadPool::workerLoop, this);
        }
    }

    ~ThreadPool() = default;

    void enqueue(Task task)
    {
        unique_lock<mutex> lock(m);
        tasks.push(task);
        cv.notify_one();
    }

    void workerLoop()
    {
        while (true)
        {
            Task task;
            {
                unique_lock<mutex> lock(m);
                cv.wait(lock, [this] { return !tasks.empty(); });

                task = tasks.front();
                tasks.pop();
            }

            // Simulate processing and sending response
            // (In a real app, MSG_NOSIGNAL should be added to the flags here to prevent SIGPIPE crashes)
            int n = send(task.clientSocket,
                         task.request.c_str(),
                         task.request.size(),
                         0);

            if (n == -1)
                perror("send");

            cout << "Worker " << this_thread::get_id()
                 << " processing: " << task.request << endl;
        }
    }
};

// ==========================================
//           SERVER FUNCTIONS
// ==========================================

int createServerSocket(int port)
{
    int sock = socket(AF_INET, SOCK_STREAM, 0);
    if (sock == -1)
    {
        perror("socket");
        exit(1);
    }

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = INADDR_ANY;

    if (bind(sock, (sockaddr *)&addr, sizeof(addr)) == -1)
    {
        perror("bind");
        close(sock);
        exit(1);
    }

    if (listen(sock, 5) == -1)
    {
        perror("listen");
        close(sock);
        exit(1);
    }
    
    // CRITICAL FOR EPOLLET: The main listening socket must be non-blocking.
    makeNonBlocking(sock);

    return sock;
}

int createEpoll(int serverSock)
{
    int epfd = epoll_create1(0);
    if (epfd == -1)
    {
        perror("epoll_create1");
        exit(1);
    }

    epoll_event ev{};
    // Watch for incoming data (EPOLLIN) AND use Edge-Triggered mode (EPOLLET)
    ev.events = EPOLLIN | EPOLLET;
    ev.data.fd = serverSock;

    if (epoll_ctl(epfd, EPOLL_CTL_ADD, serverSock, &ev) == -1)
    {
        perror("epoll_ctl: serverSock");
        exit(1);
    }

    return epfd;
}

void acceptClient(int serverSock, int epfd)
{
    sockaddr_in clientAddr{};
    socklen_t len = sizeof(clientAddr);

    // WHY A WHILE LOOP?
    // In EPOLLET mode, if 5 clients connect at the exact same millisecond, 
    // epoll only triggers ONE event. If we don't loop and accept all 5 here, 
    // the other 4 will be ignored forever.
    while (true) 
    {
        int clientSock = accept(serverSock, (sockaddr *)&clientAddr, &len);

        if (clientSock == -1)
        {
            // EAGAIN or EWOULDBLOCK means "The queue is empty, there are no more 
            // clients waiting to connect right now." This is our signal to break the loop safely.
            if (errno == EAGAIN || errno == EWOULDBLOCK)
            {
                break; 
            }

            // If it's a real error, print it and break.
            perror("accept");
            break;
        }

        // The new client socket must ALSO be non-blocking
        makeNonBlocking(clientSock);

        epoll_event clientEvent{};
        // Watch for incoming data (EPOLLIN) on this client, using Edge-Triggered (EPOLLET)
        // (Note: Removed the duplicate EPOLLET flag from your original code)
        clientEvent.events = EPOLLIN | EPOLLET; 
        clientEvent.data.fd = clientSock;

        if (epoll_ctl(epfd, EPOLL_CTL_ADD, clientSock, &clientEvent) == -1)
        {
            perror("epoll_ctl: clientSock");
        }

        // IP logging
        char clientIP[INET_ADDRSTRLEN];
        inet_ntop(AF_INET, &clientAddr.sin_addr, clientIP, INET_ADDRSTRLEN);
        cout << "Accepted connection from " << clientIP << " on fd " << clientSock << endl;
    }
}

void handleClientData(int clientSock, int epfd, ThreadPool &pool)
{
    char buffer[1024];

    cout << "Reading from fd " << clientSock << endl;

    // WHY A WHILE LOOP?
    // If a client sends 2000 bytes, but our buffer is only 1024 bytes, the first 
    // recv() will leave 976 bytes in the OS queue. Because of EPOLLET, epoll won't 
    // tell us about those 976 bytes again. We MUST keep calling recv() until it's empty.
    while (true)
    {
        int bytes = recv(clientSock, buffer, sizeof(buffer) - 1, 0);
        cout << "bytes = " << bytes << endl;

        if (bytes > 0)
        {
            // We got a chunk of data. Send it to the thread pool for processing.
            buffer[bytes] = '\0';
            cout << buffer << endl;

            Task t;
            t.clientSocket = clientSock;
            t.request = buffer;

            pool.enqueue(t);
            
            // Do NOT break here! We must loop again to see if there is more data waiting.
        }
        else if (bytes == 0)
        {
            // Client gracefully disconnected
            cout << "Client disconnected\n";
            epoll_ctl(epfd, EPOLL_CTL_DEL, clientSock, nullptr);
            close(clientSock);
            break;
        }
        else // bytes == -1
        {
            // EAGAIN or EWOULDBLOCK means "We have drained all the data from the 
            // socket. There is nothing left to read right now."
            if (errno == EAGAIN || errno == EWOULDBLOCK)
            {
                break; // Safely exit the loop and wait for epoll to notify us again later
            }

            // A real error occurred (e.g., connection reset by peer)
            perror("recv");
            epoll_ctl(epfd, EPOLL_CTL_DEL, clientSock, nullptr);
            close(clientSock);
            break;
        }
    }
}

void eventLoop(int serverSock, int epfd, ThreadPool &pool)
{
    epoll_event events[10];

    cout << "Waiting for clients..." << endl;

    // The Main Reactor Loop
    while (true)
    {
        cout << "Waiting in epoll_wait()\n";

        int ready = epoll_wait(epfd, events, 10, -1);

        if (ready == -1)
        {
            perror("epoll_wait");
            break;
        }

        cout << "epoll returned " << ready << endl;

        for (int i = 0; i < ready; i++)
        {
            int current_fd = events[i].data.fd;

            if (current_fd == serverSock)
            {
                // Event on main socket = New connection(s) to accept
                acceptClient(serverSock, epfd);
            }
            else
            {
                // Event on client socket = Data is ready to be drained
                handleClientData(current_fd, epfd, pool);
            }
        }
    }
}

// ==========================================
//                 MAIN
// ==========================================

int main()
{
    int port = 8080;

    // 1. Setup the NON-BLOCKING server socket
    int serverSock = createServerSocket(port);

    // 2. Setup epoll instance and register server socket with EPOLLET
    int epfd = createEpoll(serverSock);

    // 3. Initialize ThreadPool dynamically
    ThreadPool pool(8);

    // 4. Start the event loop
    eventLoop(serverSock, epfd, pool);

    return 0;
}