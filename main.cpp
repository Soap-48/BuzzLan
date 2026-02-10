#include <iostream>
#include <string>
#include <cstring>
#include <thread>
#include <atomic>
#include <chrono>
#include <cerrno>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <ifaddrs.h>
#include <netdb.h>

class PeerAnnouncer {
private:
    int sock_fd;
    std::atomic<bool> running;
    std::string peer_name;
    int broadcast_port;
    std::string my_ip;

    std::string get_local_ip() {
        struct ifaddrs *ifaddr, *ifa;
        char host[NI_MAXHOST];
        
        if (getifaddrs(&ifaddr) == -1) {
            return "127.0.0.1";
        }

        for (ifa = ifaddr; ifa != NULL; ifa = ifa->ifa_next) {
            if (ifa->ifa_addr == NULL) continue;
            
            int family = ifa->ifa_addr->sa_family;
            if (family == AF_INET) {
                int s = getnameinfo(ifa->ifa_addr, sizeof(struct sockaddr_in),
                                   host, NI_MAXHOST, NULL, 0, NI_NUMERICHOST);
                if (s == 0 && std::string(host) != "127.0.0.1") {
                    freeifaddrs(ifaddr);
                    return std::string(host);
                }
            }
        }
        
        freeifaddrs(ifaddr);
        return "127.0.0.1";
    }

public:
    PeerAnnouncer(const std::string& name, int port = 9999) 
        : running(false), peer_name(name), broadcast_port(port) {
        my_ip = get_local_ip();
        sock_fd = socket(AF_INET, SOCK_DGRAM, 0);
        
        if (sock_fd < 0) {
            throw std::runtime_error("Failed to create socket");
        }

        // Enable broadcast
        int broadcast_enable = 1;
        if (setsockopt(sock_fd, SOL_SOCKET, SO_BROADCAST, 
                      &broadcast_enable, sizeof(broadcast_enable)) < 0) {
            close(sock_fd);
            throw std::runtime_error("Failed to enable broadcast");
        }

        // Allow reuse of address
        int reuse = 1;
        setsockopt(sock_fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));

        // Bind to listen for broadcasts
        struct sockaddr_in addr;
        memset(&addr, 0, sizeof(addr));
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = INADDR_ANY;
        addr.sin_port = htons(broadcast_port);

        if (bind(sock_fd, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
            close(sock_fd);
            throw std::runtime_error("Failed to bind socket");
        }
    }

    ~PeerAnnouncer() {
        stop();
        close(sock_fd);
    }

    void start() {
        running = true;
        
        // Start announcement broadcaster thread
        std::thread broadcast_thread([this]() {
            this->broadcast_announcements();
        });

        // Start listener thread
        std::thread listener_thread([this]() {
            this->listen_for_peers();
        });

        broadcast_thread.detach();
        listener_thread.detach();
    }

    void stop() {
        running = false;
    }

private:
    void broadcast_announcements() {
        struct sockaddr_in broadcast_addr;
        memset(&broadcast_addr, 0, sizeof(broadcast_addr));
        broadcast_addr.sin_family = AF_INET;
        broadcast_addr.sin_port = htons(broadcast_port);
        broadcast_addr.sin_addr.s_addr = inet_addr("255.255.255.255");

        while (running) {
            std::string message = "PEER_ANNOUNCE|" + peer_name + "|" + my_ip;
            
            int sent = sendto(sock_fd, message.c_str(), message.length(), 0,
                   (struct sockaddr*)&broadcast_addr, sizeof(broadcast_addr));
            
            if (sent < 0) {
                std::cerr << "Broadcast failed: " << strerror(errno) << std::endl;
            } else {
                std::cout << "Broadcasting: " << peer_name << " @ " << my_ip 
                         << " (sent " << sent << " bytes)" << std::endl;
            }
            
            std::this_thread::sleep_for(std::chrono::seconds(5));
        }
    }

    void listen_for_peers() {
        char buffer[1024];
        struct sockaddr_in sender_addr;
        socklen_t sender_len = sizeof(sender_addr);

        std::cout << "Listening on port " << broadcast_port << "..." << std::endl;

        while (running) {
            memset(buffer, 0, sizeof(buffer));
            
            int recv_len = recvfrom(sock_fd, buffer, sizeof(buffer) - 1, 0,
                                   (struct sockaddr*)&sender_addr, &sender_len);
            
            if (recv_len > 0) {
                buffer[recv_len] = '\0';
                std::string message(buffer);
                
                char sender_ip[INET_ADDRSTRLEN];
                inet_ntop(AF_INET, &sender_addr.sin_addr, sender_ip, INET_ADDRSTRLEN);
                
                std::cout << "Received (" << recv_len << " bytes) from " 
                         << sender_ip << ": " << message << std::endl;
                
                // Parse message: PEER_ANNOUNCE|name|ip
                if (message.find("PEER_ANNOUNCE|") == 0) {
                    size_t first_pipe = message.find('|');
                    size_t second_pipe = message.find('|', first_pipe + 1);
                    
                    if (second_pipe != std::string::npos) {
                        std::string name = message.substr(first_pipe + 1, 
                                                         second_pipe - first_pipe - 1);
                        std::string ip = message.substr(second_pipe + 1);
                        
                        // Don't announce ourselves
                        if (ip != my_ip) {
                            std::cout << "Discovered peer: " << name 
                                     << " @ " << ip << std::endl;
                        } else {
                            std::cout << "(That's me, ignoring)" << std::endl;
                        }
                    }
                }
            } else if (recv_len < 0) {
                std::cerr << "Receive error: " << strerror(errno) << std::endl;
            }
        }
    }
};

int main(int argc, char* argv[]) {
    std::string peer_name = "Peer_" + std::to_string(getpid());
    
    if (argc > 1) {
        peer_name = argv[1];
    }

    std::cout << "Starting P2P Chat Peer Announcer" << std::endl;
    std::cout << "Peer Name: " << peer_name << std::endl;
    std::cout << "Press Ctrl+C to stop...\n" << std::endl;

    try {
        PeerAnnouncer announcer(peer_name);
        announcer.start();
        
        // Keep running
        while (true) {
            std::this_thread::sleep_for(std::chrono::seconds(1));
        }
    } catch (const std::exception& e) {
        std::cerr << "Error: " << e.what() << std::endl;
        return 1;
    }

    return 0;
}