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

// Must match App2's fallback directory
const std::string FALLBACK_DIR_APP2 = "./app2_disk_queue/";

// Very simple JSON escaping for strings (enough for filenames)
std::string json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 4);
    for (char c : s) {
        switch (c) {
        case '\"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n";  break;
        case '\r': out += "\\r";  break;
        case '\t': out += "\\t";  break;
        default:   out += c;      break;
        }
    }
    return out;
}

// Serialize FeatureMessage to one-line JSON
std::string feature_to_json_line(const FeatureMessage& fm) {
    std::ostringstream oss;
    oss << "{";
    oss << "\"name\":\"" << json_escape(fm.image.name) << "\",";
    oss << "\"width\":"  << fm.image.width  << ",";
    oss << "\"height\":" << fm.image.height << ",";
    oss << "\"keypoints\":[";
    for (size_t i = 0; i < fm.keypoints.size(); ++i) {
        const auto& kp = fm.keypoints[i];
        oss << "{"
            << "\"x\":"        << kp.x        << ","
            << "\"y\":"        << kp.y        << ","
            << "\"size\":"     << kp.size     << ","
            << "\"angle\":"    << kp.angle    << ","
            << "\"response\":" << kp.response << ","
            << "\"octave\":"   << kp.octave
            << "}";
        if (i + 1 < fm.keypoints.size()) oss << ",";
    }
    oss << "]";
    oss << "}";
    oss << "\n";
    return oss.str();
}

// Drain App2->App3 disk queue before live consumption
void drain_app2_disk_queue(std::ofstream& json_out) {
    if (!fs::exists(FALLBACK_DIR_APP2)) {
        std::cout << "App3: App2 disk queue directory not found. Skipping.\n";
        return;
    }

    std::cout << "App3: Draining App2 disk queue before live consumption...\n";

    for (const auto& entry : fs::directory_iterator(FALLBACK_DIR_APP2)) {
        if (!entry.is_regular_file()) continue;
        std::string path         = entry.path().string();
        std::string name_with_ext = entry.path().filename().string();

        // 1) Read raw FeatureMessage from disk
        std::ifstream infile(path, std::ios::binary | std::ios::ate);
        if (!infile.is_open()) continue;
        size_t size = static_cast<size_t>(infile.tellg());
        std::vector<uint8_t> buf(size);
        infile.seekg(0, std::ios::beg);
        infile.read(reinterpret_cast<char*>(buf.data()), size);
        infile.close();

        try {
            FeatureMessage fm = deserializeFeature(buf.data(), size);

            // 2) Write as JSON line
            json_out << feature_to_json_line(fm);
            json_out.flush();

            std::cout << "App3: recovered " << fm.image.name
                      << " from App2 disk queue.\n";

            // 3) Delete file after successful logging
            fs::remove(path);
        } catch (const std::exception& e) {
            std::cerr << "App3: ERROR deserializing App2 disk file "
                      << name_with_ext << ": " << e.what()
                      << ". Deleting file.\n";
            fs::remove(path);
        }
    }
    std::cout << "App3: Finished draining App2 disk queue.\n";
}

int main() {
    // Open JSON log file in append mode (one JSON object per line)
    std::ofstream json_out("features.jsonl", std::ios::out | std::ios::app);
    if (!json_out.is_open()) {
        std::cerr << "App3: cannot open features.jsonl for writing\n";
        return 1;
    }

    // First: drain disk queue written by App2
    drain_app2_disk_queue(json_out);
    std::cout << "App3: Disk queue drain complete. Starting live consumption.\n";

    // ZeroMQ for live messages
    void* ctx  = zmq_ctx_new();
    void* pull = zmq_socket(ctx, ZMQ_PULL);
    zmq_connect(pull, "tcp://localhost:5556");

    for (;;) {
        zmq_msg_t zmsg;
        zmq_msg_init(&zmsg);

        int r = zmq_msg_recv(&zmsg, pull, 0);
        if (r == -1) {
            std::cerr << "App3: recv failed: " << zmq_strerror(zmq_errno()) << "\n";
            zmq_msg_close(&zmsg);
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            continue;
        }

        size_t size = zmq_msg_size(&zmsg);
        auto* data  = static_cast<uint8_t*>(zmq_msg_data(&zmsg));
        FeatureMessage fm = deserializeFeature(data, size);
        zmq_msg_close(&zmsg);

        // Append JSON line
        json_out << feature_to_json_line(fm);
        json_out.flush();

        std::cout << "App3: logged " << fm.image.name
                  << " (" << fm.image.width << "x" << fm.image.height
                  << "), keypoints: " << fm.keypoints.size() << "\n";
    }

    json_out.close();
    zmq_close(pull);
    zmq_ctx_term(ctx);
    return 0;
}
