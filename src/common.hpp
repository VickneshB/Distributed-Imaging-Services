#pragma once
#include <vector>
#include <string>
#include <cstdint>
#include <opencv2/opencv.hpp>

// Image message
struct ImageMessage {
    std::string name;          // filename
    int width{};
    int height{};
    int type{};                
    std::vector<uint8_t> data; // raw bytes (continuous)
};

// Keypoint struct (POD for serialization)
struct SimpleKeyPoint {
    float x, y;
    float size;
    float angle;
    float response;
    int   octave;
};

// Feature message: image + keypoints + descriptors
struct FeatureMessage {
    ImageMessage image;
    std::vector<SimpleKeyPoint> keypoints;
    int desc_rows{};
    int desc_cols{};
    int desc_type{};
    std::vector<uint8_t> descriptors;
};

// Serialize an ImageMessage into a byte vector in App 1
inline std::vector<uint8_t> serializeImage(const ImageMessage &msg) {
    std::vector<uint8_t> buf;
    auto append = [&](const void* p, size_t n) {
        const uint8_t* b = static_cast<const uint8_t*>(p);
        buf.insert(buf.end(), b, b + n);
    };

    uint32_t nameLen = static_cast<uint32_t>(msg.name.size());
    append(&nameLen, sizeof(nameLen));
    append(msg.name.data(), msg.name.size());
    append(&msg.width, sizeof(msg.width));
    append(&msg.height, sizeof(msg.height));
    append(&msg.type, sizeof(msg.type));
    uint32_t dataLen = static_cast<uint32_t>(msg.data.size());
    append(&dataLen, sizeof(dataLen));
    if (dataLen) append(msg.data.data(), msg.data.size());
    return buf;
}

// Deserialize ImageMessage from raw bytes in App 2
inline ImageMessage deserializeImage(const uint8_t* data, size_t size) {
    ImageMessage msg;
    auto read = [&](void* dst, size_t n, size_t &off) {
        std::memcpy(dst, data + off, n);
        off += n;
    };
    size_t off = 0;
    uint32_t nameLen = 0;
    read(&nameLen, sizeof(nameLen), off);
    msg.name.assign(reinterpret_cast<const char*>(data + off), nameLen);
    off += nameLen;
    read(&msg.width, sizeof(msg.width), off);
    read(&msg.height, sizeof(msg.height), off);
    read(&msg.type, sizeof(msg.type), off);
    uint32_t dataLen = 0;
    read(&dataLen, sizeof(dataLen), off);
    msg.data.resize(dataLen);
    if (dataLen) read(msg.data.data(), dataLen, off);
    return msg;
}

// Serialize FeatureMessage in App 2
inline std::vector<uint8_t> serializeFeature(const FeatureMessage &msg) {
    std::vector<uint8_t> buf = serializeImage(msg.image);
    auto append = [&](const void* p, size_t n) {
        const uint8_t* b = static_cast<const uint8_t*>(p);
        buf.insert(buf.end(), b, b + n);
    };
    uint32_t kpCount = static_cast<uint32_t>(msg.keypoints.size());
    append(&kpCount, sizeof(kpCount));
    if (kpCount) append(msg.keypoints.data(), kpCount * sizeof(SimpleKeyPoint));
    append(&msg.desc_rows, sizeof(msg.desc_rows));
    append(&msg.desc_cols, sizeof(msg.desc_cols));
    append(&msg.desc_type, sizeof(msg.desc_type));
    uint32_t descLen = static_cast<uint32_t>(msg.descriptors.size());
    append(&descLen, sizeof(descLen));
    if (descLen) append(msg.descriptors.data(), descLen);
    return buf;
}

// Deserialize FeatureMessage in App 3
inline FeatureMessage deserializeFeature(const uint8_t* data, size_t size) {
    FeatureMessage fm;
    size_t off = 0;

    // Reuse deserializeImage by copying its logic
    auto read = [&](void* dst, size_t n) {
        std::memcpy(dst, data + off, n);
        off += n;
    };

    // ImageMessage
    uint32_t nameLen = 0;
    read(&nameLen, sizeof(nameLen));
    fm.image.name.assign(reinterpret_cast<const char*>(data + off), nameLen);
    off += nameLen;
    read(&fm.image.width, sizeof(fm.image.width));
    read(&fm.image.height, sizeof(fm.image.height));
    read(&fm.image.type, sizeof(fm.image.type));
    uint32_t dataLen = 0;
    read(&dataLen, sizeof(dataLen));
    fm.image.data.resize(dataLen);
    if (dataLen) { read(fm.image.data.data(), dataLen); }

    // Keypoints
    uint32_t kpCount = 0;
    read(&kpCount, sizeof(kpCount));
    fm.keypoints.resize(kpCount);
    if (kpCount) { read(fm.keypoints.data(), kpCount * sizeof(SimpleKeyPoint)); }

    // Descriptor meta
    read(&fm.desc_rows, sizeof(fm.desc_rows));
    read(&fm.desc_cols, sizeof(fm.desc_cols));
    read(&fm.desc_type, sizeof(fm.desc_type));
    uint32_t descLen = 0;
    read(&descLen, sizeof(descLen));
    fm.descriptors.resize(descLen);
    if (descLen) { read(fm.descriptors.data(), descLen); }
    return fm;
}



// Helpers to convert between cv::Mat and ImageMessage
inline ImageMessage matToImageMessage(const cv::Mat &img, const std::string &name) {
    ImageMessage m;
    m.name = name;
    m.width = img.cols;
    m.height = img.rows;
    m.type = img.type();
    size_t dataSize = img.total() * img.elemSize();
    m.data.assign(img.data, img.data + dataSize);
    return m;
}

inline cv::Mat imageMessageToMat(const ImageMessage &m) {
    cv::Mat img(m.height, m.width, m.type, const_cast<uint8_t*>(m.data.data()));
    return img.clone(); // own storage
}
