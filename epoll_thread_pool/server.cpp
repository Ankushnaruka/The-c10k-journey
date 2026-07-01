/* ============================================================================
 * HIGH-PERFORMANCE SERVER (Epoll + Thread Pool / Reactor Pattern)
 * * * Architecture Flow:
 * 1. MAIN THREAD (The Boss / Reactor): 
 * - Runs the `epoll_wait` loop.
 * - Its ONLY job is to handle network events as fast as possible.
 * - Accepts new clients and reads incoming data.
 * - NEVER does heavy processing. Instead, it packages the data into a "Task"
 * and drops it into the Thread Pool's queue.
 * * 2. THREAD POOL (The Workers):
 * - A group of pre-spawned threads sitting idle (sleeping).
 * - When the Main Thread adds a Task, it wakes up one worker.
 * - The worker processes the data, sends the response back to the client, 
 * and goes back to sleep.
 * ============================================================================ */

#include <sys/epoll.h>
#include <iostream>
#include <bits/stdc++.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <netinet/in.h> // AF_INET, sockaddr_in
#include <arpa/inet.h>  // inet_addr(), inet_pton(), etc.
#include <unistd.h>
#include <thread>
using namespace std;

// 1. THE TASK DEFINITION
// This struct holds everything a worker thread needs to do its job.
struct Task
{
    int clientSocket;    // Who to send the response back to
    std::string request; // The data we received (later, this could be an HTTP request)
};

// 2. THE THREAD POOL
class ThreadPool
{
private:
    vector<thread> workers; // The actual worker threads
    queue<Task> tasks;      // The queue where the main thread drops work

    // Synchronization primitives to prevent threads from colliding
    mutex m;                
    condition_variable cv;  // Used to make threads sleep when there is no work

public:
    // Constructor: Spawns 'n' threads that immediately start running workerLoop()
    ThreadPool(int n)
    {
        for (int i = 0; i < n; i++)
        {
            workers.emplace_back(
                &ThreadPool::workerLoop,
                this); 
        }
    }

    ~ThreadPool() = default;

    // enqueue (Producer): Called by the MAIN thread to assign work.
    void enqueue(Task task)
    {
        unique_lock<mutex> lock(m); // Lock the queue
        tasks.push(task);           // Add the task
        cv.notify_one();            // Ring the bell to wake up exactly ONE sleeping worker thread
    }                               // Lock is automatically released here

    // workerLoop (Consumer): The infinite loop running inside every worker thread.
    void workerLoop()
    {
        while (true)
        {
            Task task;

            {
                unique_lock<mutex> lock(m);

                // cv.wait puts the thread to sleep WITHOUT spinning the CPU.
                // It wakes up only when notify_one() is called AND the queue is not empty.
                cv.wait(lock, [this] { return !tasks.empty(); });

                // Grab the next task in line
                task = tasks.front();
                tasks.pop();
            } // Mutex is unlocked here so other threads can access the queue

            // --- HEAVY LIFTING HAPPENS HERE ---
            // The worker thread handles the sending. The main thread is already 
            // back to handling other clients!
            int n = send(task.clientSocket,
                         task.request.c_str(),
                         task.request.size(),
                         0);

            if (n == -1)
                perror("send");

            cout << "Worker "
                 << this_thread::get_id()
                 << " processing: "
                 << task.request
                 << endl;
        }
    }
};

// Create a global pool of 8 worker threads
ThreadPool pool(8);

// ==========================================
//               MAIN EVENT LOOP
// ==========================================
int main()
{
    // Standard socket setup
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

    // Set up epoll
    int epfd = epoll_create1(0);

    if (epfd == -1)
    {
        perror("epoll_create1");
        return 1;
    }
    cout << "Waiting for a client..." << endl;

    // Register the main server socket with epoll
    epoll_event ev{};
    ev.events = EPOLLIN;
    ev.data.fd = sock;

    epoll_ctl(epfd, EPOLL_CTL_ADD, sock, &ev);

    epoll_event events[10];

    // The Reactor Loop
    while (true)
    {
        cout << "Waiting in epoll_wait()\n";

        // Block until a socket is ready
        int ready = epoll_wait(epfd, events, 10, -1);

        cout << "epoll returned " << ready << " events" << endl;
        
        for (int i = 0; i < ready; i++)
        {
            cout << "Event on fd: " << events[i].data.fd << endl;
            
            // a) NEW CONNECTION
            if (events[i].data.fd == sock)
            {
                sockaddr_in clientAddr{};
                socklen_t len = sizeof(clientAddr);

                int clientSock = accept(sock, (sockaddr *)&clientAddr, &len);

                epoll_event clientEvent{};
                clientEvent.events = EPOLLIN;
                clientEvent.data.fd = clientSock;

                if (epoll_ctl(epfd, EPOLL_CTL_ADD, clientSock, &clientEvent) == -1)
                {
                    perror("epoll_ctl");
                }

                cout << "Accepted new client on fd " << clientSock << endl;
            }
            // b) EXISTING CLIENT SENT DATA
            else
            {
                char buffer[1024];

                cout << "Reading from fd " << events[i].data.fd << endl;
                
                // Read the data on the MAIN thread
                int bytes = recv(events[i].data.fd, buffer, sizeof(buffer) - 1, 0);
                cout << "bytes read = " << bytes << endl;

                if (bytes > 0)
                {
                    buffer[bytes] = '\0';
                    cout << "Received: " << buffer << endl;
                    
                    // --- THE MAGIC HAPPENS HERE ---
                    // Instead of processing and sending the response here (which 
                    // would block the event loop), we package it into a Task...
                    Task t;
                    t.clientSocket = events[i].data.fd;
                    t.request = buffer;

                    // ...and hand it off to the Thread Pool! The main loop 
                    // instantly loops back around to handle the next event.
                    pool.enqueue(t);
                }
                else if (bytes == 0)
                {
                    cout << "Client disconnected\n";
                    epoll_ctl(epfd, EPOLL_CTL_DEL, events[i].data.fd, nullptr);
                    close(events[i].data.fd);
                }
                // *Note: A bytes < 0 check for errors would be perfect here!
            }
        }
    }
}