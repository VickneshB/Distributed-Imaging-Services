#include "common.hpp"

#include <zmq.h>
#include <opencv2/features2d.hpp>
#include <opencv2/opencv.hpp>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <thread>
#include <chrono>
#include <vector>
#include <string>


namespace fs = std::filesystem;

// Disk queue for images that App1 could not send over network
const std::string FALLBACK_DIR_APP1 = "./app1_disk_queue/";
// Disk queue for feature messages that App2 could not send to App3
const std::string FALLBACK_DIR_APP2 = "./app2_disk_queue/";

// Forward declarations
void process_and_send(void* push, const cv::Mat& img, const std::string& name);
void check_disk_queue_app1(void* push);
void check_disk_queue_app2(void* push);

// SIFT detector (global for reuse)
cv::Ptr<cv::SIFT> sift = cv::SIFT::create();

int main() {
    // ZeroMQ context
    void* ctx  = zmq_ctx_new();
    void* pull = zmq_socket(ctx, ZMQ_PULL);
    void* push = zmq_socket(ctx, ZMQ_PUSH);

    // Set HWMs
    int hwm = 1000;
    zmq_setsockopt(pull, ZMQ_RCVHWM, &hwm, sizeof(hwm));
    zmq_setsockopt(push, ZMQ_SNDHWM, &hwm, sizeof(hwm));

    // Connect to App1, bind for App3
    zmq_connect(pull, "tcp://localhost:5555");
    zmq_bind(push,  "tcp://*:5556");

    std::cout << "App2: Initialized. PULL connected to App1, PUSH bound for App3.\n";

    // Ensure App2->App3 fallback directory exists
    {
        if (!fs::exists(FALLBACK_DIR_APP2)) {
            std::cout << "App2: Creating fallback directory: " << FALLBACK_DIR_APP2 << "\n";
            std::error_code ec;
            if (!fs::create_directories(FALLBACK_DIR_APP2, ec)) {
                std::cerr << "App2: FATAL: create_directories(" << FALLBACK_DIR_APP2
                          << ") failed: " << ec.message() << "\n";
                zmq_close(pull);
                zmq_close(push);
                zmq_ctx_term(ctx);
                return 1;
            }
        } else {
            std::cout << "App2: Fallback directory already exists: " << FALLBACK_DIR_APP2 << "\n";
        }
    }

    // 1. Startup/Recovery Phase: drain disk queues
    check_disk_queue_app1(push);  // images saved by App1
    check_disk_queue_app2(push);  // features previously unsent to App3

    std::cout << "App2: Disk queues processed. Starting live network consumption.\n";

    // 2. Runtime Phase: listen to network from App1
    for (;;) {
        zmq_msg_t zmsg;
        zmq_msg_init(&zmsg);

        int r = zmq_msg_recv(&zmsg, pull, 0);  // blocking receive
        if (r == -1) {
            std::cerr << "App2: Recv failed: " << zmq_strerror(zmq_errno()) << "\n";
            zmq_msg_close(&zmsg);
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            continue;
        }

        size_t size = zmq_msg_size(&zmsg);
        auto* data  = static_cast<uint8_t*>(zmq_msg_data(&zmsg));
        ImageMessage im = deserializeImage(data, size);
        zmq_msg_close(&zmsg);

        cv::Mat img = imageMessageToMat(im);
        if (img.empty()) {
            std::cerr << "App2: ERROR: received empty image " << im.name << ", skipping.\n";
            continue;
        }

        // Process and send to App3 (with its own disk fallback)
        process_and_send(push, img, im.name);
    }

    zmq_close(pull);
    zmq_close(push);
    zmq_ctx_term(ctx);
    return 0;
}

// Process image with SIFT and send FeatureMessage to App3
void process_and_send(void* push, const cv::Mat& img, const std::string& name) {
    cv::Mat gray;
    cv::cvtColor(img, gray, cv::COLOR_BGR2GRAY);

    std::vector<cv::KeyPoint> kps;
    cv::Mat desc;
    sift->detectAndCompute(gray, cv::noArray(), kps, desc);

    // Build FeatureMessage
    ImageMessage im = matToImageMessage(img, name);
    FeatureMessage fm;
    fm.image = im;

    fm.keypoints.reserve(kps.size());
    for (const auto& kp : kps) {
        SimpleKeyPoint skp;
        skp.x = kp.pt.x;
        skp.y = kp.pt.y;
        skp.size = kp.size;
        skp.angle = kp.angle;
        skp.response = kp.response;
        skp.octave = kp.octave;
        fm.keypoints.push_back(skp);
    }

    fm.desc_rows = desc.rows;
    fm.desc_cols = desc.cols;
    fm.desc_type = desc.type();
    size_t descBytes = desc.total() * desc.elemSize();
    fm.descriptors.assign(desc.data, desc.data + descBytes);

    std::vector<uint8_t> outBuf = serializeFeature(fm);

    zmq_msg_t out;
    zmq_msg_init_size(&out, outBuf.size());
    std::memcpy(zmq_msg_data(&out), outBuf.data(), outBuf.size());

    int s = zmq_msg_send(&out, push, ZMQ_DONTWAIT);
    zmq_msg_close(&out);

    std::cout << "App2: processed " << name
              << " with " << kps.size() << " keypoints\n";

    if (s == -1) {
        int err = zmq_errno();
        std::string fallback_path = FALLBACK_DIR_APP2 + name + ".dat";
        std::ofstream outfile(fallback_path, std::ios::out | std::ios::binary);
        if (outfile.is_open()) {
            outfile.write(reinterpret_cast<const char*>(outBuf.data()), outBuf.size());
            outfile.close();
            std::cerr << "App2: send to App3 failed (" << zmq_strerror(err)
                      << "). Saved " << name << " to App2 disk queue.\n";
        } else {
            std::cerr << "App2: FATAL: send to App3 failed AND cannot save "
                      << name << " to " << fallback_path << "\n";
        }
    }
}

// Recover images that App1 saved to disk when send to App2 failed
void check_disk_queue_app1(void* push) {
    if (!fs::exists(FALLBACK_DIR_APP1)) {
        std::cout << "App2: App1 disk queue directory not found. Skipping.\n";
        return;
    }

    std::cout << "App2: Checking App1 disk queue for fallback images...\n";

    for (const auto& entry : fs::directory_iterator(FALLBACK_DIR_APP1)) {
        if (!entry.is_regular_file()) continue;
        std::string path = entry.path().string();
        std::string name_with_ext = entry.path().filename().string();

        // 1. Read raw serialized ImageMessage from disk
        std::ifstream infile(path, std::ios::binary | std::ios::ate);
        if (!infile.is_open()) continue;
        size_t size = static_cast<size_t>(infile.tellg());
        std::vector<uint8_t> buf(size);
        infile.seekg(0, std::ios::beg);
        infile.read(reinterpret_cast<char*>(buf.data()), size);
        infile.close();

        try {
            ImageMessage im = deserializeImage(buf.data(), size);
            cv::Mat img = imageMessageToMat(im);
            if (img.empty()) {
                std::cerr << "App2: ERROR: Deserialized image " << name_with_ext
                          << " is empty. Deleting file.\n";
                fs::remove(path);
            } else {
                std::cout << "App2: Recovering image: " << im.name
                          << " from App1 disk queue.\n";
                process_and_send(push, img, im.name);
                fs::remove(path);
            }
        } catch (const std::exception& e) {
            std::cerr << "App2: ERROR deserializing App1 disk file "
                      << name_with_ext << ": " << e.what()
                      << ". Deleting file.\n";
            fs::remove(path);
        }
    }
}

// Recover FeatureMessages that App2 could not send to App3
void check_disk_queue_app2(void* push) {
    if (!fs::exists(FALLBACK_DIR_APP2)) {
        std::cout << "App2: App2->App3 disk queue directory not found. Skipping.\n";
        return;
    }

    std::cout << "App2: Checking App2 disk queue for unsent feature data...\n";

    for (const auto& entry : fs::directory_iterator(FALLBACK_DIR_APP2)) {
        if (!entry.is_regular_file()) continue;
        std::string path = entry.path().string();
        std::string name_with_ext = entry.path().filename().string();

        // 1. Read raw serialized FeatureMessage from disk
        std::ifstream infile(path, std::ios::binary | std::ios::ate);
        if (!infile.is_open()) continue;
        size_t size = static_cast<size_t>(infile.tellg());
        std::vector<uint8_t> buf(size);
        infile.seekg(0, std::ios::beg);
        infile.read(reinterpret_cast<char*>(buf.data()), size);
        infile.close();

        try {
            FeatureMessage fm = deserializeFeature(buf.data(), size);

            // Re-send to App3
            std::vector<uint8_t> outBuf = serializeFeature(fm);
            zmq_msg_t out;
            zmq_msg_init_size(&out, outBuf.size());
            std::memcpy(zmq_msg_data(&out), outBuf.data(), outBuf.size());
            int s = zmq_msg_send(&out, push, ZMQ_DONTWAIT);
            zmq_msg_close(&out);

            if (s == -1) {
                std::cerr << "App2: ERROR resending feature file " << name_with_ext
                          << " to App3: " << zmq_strerror(zmq_errno()) << ". Keeping file.\n";
            } else {
                std::cout << "App2: Successfully resent feature data for "
                          << fm.image.name << " from disk to App3. Deleting file.\n";
                fs::remove(path);
            }
        } catch (const std::exception& e) {
            std::cerr << "App2: ERROR deserializing App2 disk file "
                      << name_with_ext << ": " << e.what()
                      << ". Deleting file.\n";
            fs::remove(path);
        }
    }
}
