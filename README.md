# Distributed Imaging Services – C++ Assessment

This project implements a distributed image processing system in modern C++ with three separate Linux processes that communicate over IPC. It follows the Voyis “Distributed Imaging Services” brief: App 1 generates image data, App 2 extracts SIFT features, and App 3 logs processed data for future analysis. 

## Architecture Overview

There are three executables:

- **App 1 – Image Generator (`image_generator`)**  
  - Reads images from a folder (for example `./dataset`).   
  - Serializes each image (width, height, type, raw bytes) into an `ImageMessage`.   
  - Sends images via ZeroMQ **PUSH** on `tcp://*:5555` to App 2.   
  - If the IPC send fails (high-water mark or broken connection), saves the serialized image into `./app1_disk_queue/` for later replay. 

- **App 2 – Feature Extractor (`feature_extractor`)**  
  - On startup, drains any pending `ImageMessage` files from `./app1_disk_queue/`, deserializes and processes them, and then starts receiving new images from App 1 over ZeroMQ.
  - Receives `ImageMessage`s from App 1 via ZeroMQ **PULL** on `tcp://localhost:5555`.   
  - Uses OpenCV SIFT (`cv::SIFT::create`, `detectAndCompute`) to extract keypoints and descriptors from each image.   
  - Builds a `FeatureMessage` containing the original image data, keypoints, and descriptors, and sends it via ZeroMQ **PUSH** on `tcp://*:5556` to App 3.   
  - On startup, drains any images in `./app1_disk_queue/` and re-processes them, then drains any unsent feature messages in `./app2_disk_queue/`.   
  - If sending to App 3 fails, saves the serialized `FeatureMessage` to `./app2_disk_queue/` for later replay. 

- **App 3 – Data Logger (`data_logger`)**  
  - On startup, drains the `./app2_disk_queue/` directory, deserializes each `FeatureMessage`, and logs it.   
  - Connects a ZeroMQ **PULL** socket to `tcp://localhost:5556` and continuously receives live `FeatureMessage`s from App 2.   
  - Logs each message as a single JSON object per line into `features.jsonl` (NDJSON), which serves as the “database” for later analysis. 

All three applications are loosely coupled, can be started in any order, and tolerate downstream apps exiting or restarting thanks to disk-backed queues and non-blocking sends. 

---

## Dependencies

Tested on Ubuntu (Linux). The system requirements are:

- C++17 compiler (g++ or clang++)
- CMake ≥ 3.10
- OpenCV (image loading, color conversion, SIFT) 
- ZeroMQ (IPC between processes) 
- Standard C++ library (`std::filesystem`, `std::thread`, etc.) 

Install everything on Ubuntu in one command:

```
sudo apt update && sudo apt install -y
build-essential
cmake
libopencv-dev
libzmq3-dev
```

---

## Building

From the project root (directory containing `CMakeLists.txt` and `src/`):

```
mkdir build
cd build
cmake ..
cmake --build . # or: make
```

This produces three executables in `build/`:

- `image_generator`
- `feature_extractor`
- `data_logger` 

---

## Running the System

Assume you have a folder `dataset/` at the project root containing your test images (for example a mix of KITTI and Cityscapes PNGs).

### 1. Start App 3 – Data Logger

Open a first terminal:
```
cd path/to/project/build
./data_logger
```

You should see output like:
```
App3: Draining App2 disk queue before live consumption...
App3: Finished draining App2 disk queue.
App3: Disk queue drain complete. Starting live consumption.
```

Leave this terminal open; App3 will keep running and wait for data.

### 2. Start App 2 – Feature Extractor

Open a second terminal:
```
cd path/to/project/build
./feature_extractor
```

Typical output:
```
App2: Initialized. PULL connected to App1, PUSH bound for App3.
App2: Fallback directory already exists: ./app2_disk_queue/
App2: Checking App1 disk queue for fallback images...
App2: Checking App2 disk queue for unsent feature data...
App2: Disk queues processed.
```

Keep this terminal open; App2 will wait for images from App1.

### 3. Start App 1 – Image Generator

Open a third terminal:
```
cd path/to/project/build
./image_generator /path/to/dataset
```

Typical output:


```
App1: Fallback directory already exists: ./app1_disk_queue/
App1: Initialized. PUSH socket bound to tcp://*:5555
App1: Waiting for App2 READY...
App1: Received READY-OK from App2. Starting stream.
App1: sent 000082_11.png (1242x375) via Network.
```

When everything is running you should see:

- In App1 logs, lines such as:  
  `App1: sent 000082_11.png (1242x375) via Network.`
- In App2 logs, lines such as:  
  `App2: processed 000082_11.png with XXXX keypoints`
- In App3 logs, lines such as:  
  `App3: logged 000082_11.png (1242x375), keypoints: XXXX`

To stop the system, press `Ctrl+C` in each terminal window in any order.

---

## Failure Handling and Disk Queues

To avoid losing data if a consumer is down or ZeroMQ buffers are full, the system uses simple disk-backed queues:

- **App1 → App2**
  - If `zmq_msg_send` from App1 fails, the serialized `ImageMessage` is written to `./app1_disk_queue/<filename>.dat`.
  - On the next App2 startup, `check_disk_queue_app1` reads, deserializes, re-processes, and deletes these files.

- **App2 → App3**
  - If `zmq_msg_send` from App2 fails, the serialized `FeatureMessage` is written to `./app2_disk_queue/<filename>.dat`.
  - On the next App3 startup, `drain_app2_disk_queue` reads, deserializes, logs them to `features.jsonl`, and deletes the files.

This design allows all three apps to be started or stopped in any order, while preserving all processed frames via disk-backed queues.

---

## Data Format

The common message structures are defined in `common.hpp`.

- **ImageMessage**
  - Fields: `name` (string), `width`, `height`, `type` (OpenCV mat type), `data` (raw bytes).

- **FeatureMessage**
  - Contains an `ImageMessage`.
  - `keypoints`: array of `SimpleKeyPoint` (x, y, size, angle, response, octave).
  - `descriptors`: flattened descriptor matrix with row count, column count, and type metadata.

- **App3 output (`features.jsonl`)**
  - One JSON object per line with fields: `name`, `width`, `height`, and `keypoints` (array of `{x, y, size, angle, response, octave}`).

This NDJSON format is easy to parse with Python, `jq`, or any JSON-capable tool.

---