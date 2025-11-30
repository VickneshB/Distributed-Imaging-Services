#include "common.hpp"

#include <zmq.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <thread>
#include <chrono>
#include <vector>
#include <cstring>

namespace fs = std::filesystem;

// Folder where App1 will save images if sending to App2 fails
const std::string FALLBACK_DIR = "./app1_disk_queue/";

// Send one image to App2 (or save it to disk if send fails)
void send_image(void* sock, const cv::Mat& img, const std::string& name) {
    // Convert OpenCV image and name into our ImageMessage struct
    ImageMessage msg = matToImageMessage(img, name);

    // Serialize the ImageMessage into a byte buffer
    std::vector<uint8_t> buf = serializeImage(msg);

    // Create a ZeroMQ message and copy the bytes into it
    zmq_msg_t zmsg;
    zmq_msg_init_size(&zmsg, buf.size());
    std::memcpy(zmq_msg_data(&zmsg), buf.data(), buf.size());

    // Try to send to App2 without blocking
    int s = zmq_msg_send(&zmsg, sock, ZMQ_DONTWAIT);
    zmq_msg_close(&zmsg);

    if (s == -1) {
        // Send failed, get the ZeroMQ error code
        int err = zmq_errno();
        std::string fallback_path = FALLBACK_DIR + name + ".dat";

        // Open a file to save the serialized image on disk
        std::ofstream outfile(fallback_path, std::ios::out | std::ios::binary);
        if (outfile.is_open()) {
            outfile.write(reinterpret_cast<const char*>(buf.data()), buf.size());
            outfile.close();

            // Print different messages depending on the error
            if (err == EAGAIN) {
                // High-water mark reached or no receiver ready
                std::cerr << "App1: Network failed (HWM). Saved **"
                          << name << "** to disk queue.\n";
            } else {
                // Some other connection error
                std::cerr << "App1: Connection error (" << zmq_strerror(err)
                          << "). Saved **" << name << "** to disk queue.\n";
            }
        } else {
            // Could not write to disk and also failed to send: fatal problem
            std::cerr << "App1: FATAL ERROR: Cannot save to disk and network failed for "
                      << name << ".\n";
        }
    } else {
        // Send was successful, log what we sent in terminal
        std::cout << "App1: sent " << name
                  << " (" << msg.width << "x" << msg.height << ") via Network.\n";
    }
}

int main(int argc, char** argv) {
    // Default image folder is ./dataset, but user can override with first argument
    std::string folder = "./dataset";
    if (argc > 1) folder = argv[1];

    // Make sure the fallback folder exists (for disk queue)
    if (!fs::exists(FALLBACK_DIR)) {
        std::cout << "App1: Attempting to create fallback directory: "
                  << FALLBACK_DIR << "\n";
        std::error_code ec;
        if (!fs::create_directories(FALLBACK_DIR, ec)) {
            // If we cannot create this folder, treat it as an error
            std::cerr << "App1: FATAL ERROR: Could not create fallback directory: "
                      << ec.message() << "\n";
            return 1;
        } else {
            std::cout << "App1: Successfully created fallback directory.\n";
        }
    } else {
        std::cout << "App1: Fallback directory already exists: "
                  << FALLBACK_DIR << "\n";
    }

    // Create ZeroMQ context and a PUSH socket to send images to App2
    void* ctx  = zmq_ctx_new();
    void* sock = zmq_socket(ctx, ZMQ_PUSH);

    // Set high-water mark to limit queued messages in ZeroMQ
    int hwm = 1000;
    zmq_setsockopt(sock, ZMQ_SNDHWM, &hwm, sizeof(hwm));

    // Bind the socket so App2 can connect to tcp://localhost:5555
    int rc = zmq_bind(sock, "tcp://*:5555");
    if (rc != 0) {
        std::cerr << "App1: bind failed: " << zmq_strerror(zmq_errno()) << "\n";
        zmq_close(sock);
        zmq_ctx_term(ctx);
        return 1;
    }

    std::cout << "App1: Initialized. PUSH socket bound to tcp://*:5555\n";

    // Wait a short time so App2 and App3 can start and drain their queues
    // This delay was added because when App 2 is started before App 1 and when App 1 is started, the images starts to flow before the connection is established.
    std::cout << "App1: Waiting 1 second to allow App2/App3 to start and drain queues...\n";
    std::this_thread::sleep_for(std::chrono::seconds(1));

    for (;;) {
        for (auto &p : fs::directory_iterator(folder)) {
            // Skipping files that is not a regular file
            if (!p.is_regular_file()) continue;
            std::string path = p.path().string();

            // Read the image from disk
            cv::Mat img = cv::imread(path, cv::IMREAD_COLOR);
            if (img.empty()) continue; // skip unreadable files

            // Send this image (or put it in the disk queue if sending fails)
            send_image(sock, img, p.path().filename().string());

            // Small delay between images to avoid flooding the pipeline
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        // After finishing the folder, start again from the beginning to repeat the images until canceled by the user.
    }

    // Clean up ZeroMQ resources (not reached in normal run because of infinite loop)
    zmq_close(sock);
    zmq_ctx_term(ctx);
    return 0;
}
