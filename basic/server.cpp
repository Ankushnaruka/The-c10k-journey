/* ============================================================================
 * SERVER DESCRIPTION:
 * This is a basic, single-threaded, blocking TCP Echo Server. 
 * * Flow of execution:
 * 1. Creates a TCP socket.
 * 2. Binds the socket to port 8080 on all available network interfaces.
 * 3. Listens for incoming client connections.
 * 4. Enters an infinite loop where it:
 * a) Blocks (waits) until a client connects.
 * b) Accepts the connection.
 * c) Reads the data sent by the client.
 * d) Echoes (sends) that exact same data back to the client.
 * e) Closes the connection with that specific client.
 * * Note: Because this is single-threaded and blocking, it can only handle 
 * one client at a time. While it is processing one client, others must wait 
 * in the connection queue.
 * ============================================================================ */

#include <iostream>
#include <bits/stdc++.h>  // Includes all standard C++ libraries (convenient, but heavy)
#include <sys/socket.h>   // Core socket functions (socket, bind, listen, accept)
#include <sys/types.h>    // Defines data types used in system calls
#include <netinet/in.h>   // Internet address family (AF_INET, sockaddr_in)
#include <arpa/inet.h>    // IP address conversion functions (inet_ntoa, etc.)
#include <unistd.h>       // POSIX operating system API (close())

using namespace std;

int main(){
    // 1. CREATE THE SOCKET
    // AF_INET: Use IPv4
    // SOCK_STREAM: Use TCP (reliable, connection-oriented)
    // 0: Use the default protocol for TCP
    int sock = socket(AF_INET, SOCK_STREAM, 0);
    
    // 2. DEFINE THE SERVER ADDRESS
    sockaddr_in addr{};               // Initialize the structure with zeros
    addr.sin_family = AF_INET;        // Address family (IPv4)
    addr.sin_port = htons(8080);      // Port to listen on (htons converts to network byte order)
    addr.sin_addr.s_addr = INADDR_ANY;// Listen on all available network interfaces (e.g., localhost and public IP)

    // Check if socket creation failed (-1 indicates an error)
    if (sock == -1) {
        perror("socket"); // Prints the system error message
        return 1;
    }

    // 3. BIND THE SOCKET
    // Attach the socket file descriptor to the specific IP and port we defined above.
    if (bind(sock, (sockaddr*)&addr, sizeof(addr)) == -1) {
        perror("bind");
        close(sock); // Always clean up resources on failure
        return 1;
    }

    // 4. LISTEN FOR CONNECTIONS
    // Tell the operating system to start queuing incoming connections for this socket.
    // '5' is the backlog: the maximum number of pending connections allowed in the queue.
    if (listen(sock, 5) == -1) {
        perror("listen");
        close(sock);
        return 1;
    }

    cout << "Waiting for a client..." << endl;

    // Buffer to hold incoming data from clients
    char buffer[1024];

    // 5. MAIN EVENT LOOP
    // Continuously accept and handle clients one by one.
    while (true){
        sockaddr_in clientAddr{};               // Structure to hold the connecting client's IP and port
        socklen_t clientSize = sizeof(clientAddr); // Size of the client address structure

        // a) ACCEPT A CONNECTION
        // This call BLOCKS (pauses the program) until a client actually connects.
        // It returns a BRAND NEW socket descriptor specifically for this one client.
        int clientSock = accept(
            sock,
            (sockaddr*)&clientAddr,
            &clientSize
        );

        // Check if accepting the client failed
        if (clientSock == -1) {
            perror("accept");
            close(sock);
            return 1;
        }

        // Print the IP address of the connected client
        // inet_ntoa converts the raw network address into a readable string (e.g., "192.168.1.5")
        cout << "Client connected from "
             << inet_ntoa(clientAddr.sin_addr)
             << endl;

        // b) READ DATA FROM THE CLIENT
        // This also blocks until the client sends data.
        // We read up to 1023 bytes to leave room for the null-terminator.
        int bytes = recv(clientSock,
                        buffer,
                        sizeof(buffer) - 1, // Leave space for '\0'
                        0);

        // If bytes is 0, the client disconnected gracefully. 
        // If less than 0, an error occurred.
        if (bytes <= 0)
        {
            cout << "Client disconnected\n";
            break; // Note: In a real server, you'd usually 'continue' to the next client instead of breaking the loop
        }

        // Null-terminate the received data so it can be safely treated as a C-string
        buffer[bytes] = '\0';

        cout << "Client: " << buffer << endl;

        // c) SEND DATA BACK TO THE CLIENT (Echo)
        // Send the exact same buffer we just received back to the client socket.
        send(clientSock,
            buffer,
            bytes,
            0);
            
        // d) CLOSE THE CLIENT CONNECTION
        // Since this is a simple echo server, we immediately hang up after one message.
        close(clientSock);
    }
    
    // 6. SHUTDOWN
    // Close the main listening socket when the server completely shuts down.
    close(sock);
}