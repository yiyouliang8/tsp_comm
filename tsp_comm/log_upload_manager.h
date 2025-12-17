#pragma once

#include <csignal>
#include <string>
#include <vector>
#include <utility>
#include <iostream>
#include <iomanip> 
#include <mutex>
#include <condition_variable>
#include <atomic>
#include <thread>
#include <queue>
#include <optional>
#include <pybind11/pybind11.h>
#include <pybind11/embed.h>
#include "libSysInfo/ISysInfoInterface.h"
#include "tbox_ctrl/TboxController.h"
#include <glog/logging.h>
namespace py = pybind11;

// ---------------------------
// 内部上传任务结构
// ---------------------------
struct LogUploadTask {
    long start_time_ms;
    long end_time_ms;
    std::string file_name;
    std::string path;
    std::string seq_no;
    bool wifi_available=false;
};

// ---------------------------
// LogUploadManager 单 worker
// ---------------------------
class LogUploadManager {
public:
    using ProcessFn = std::function<int(const LogUploadTask&)>;
    explicit LogUploadManager(ProcessFn process_fn)
          :process_fn_(std::move(process_fn)),
            keepalive_ms_(200) {}

        LogUploadManager();

     std::string vectorToASCIIString(const std::vector<char>& data);

     std::string vectorToHexString(const std::vector<char>& data);

     int process_log_upload_impl(const LogUploadTask& task);

     int init();

    ~LogUploadManager();

    void start_keepalive();

    void stop();

    void enqueue(LogUploadTask task);

    bool InitSuccess();

    void worker_loop();

    std::string timestampToReadable(long long timestamp_ms);

    void set_wifi_status(bool wifi_available);

    enum class RegionType : uint8_t {
        Domestic      = 0x00,  // 0
        MiddleEast    = 0x01,  // 1
        CentralAsia   = 0x02,  // 2
        ReservedRange = 0x03,  // 表示 0x03 .. 0x3F 这类保留值
        Invalid
    };
    enum class Env {
        P =1,
        PP=2,
        QA=3
    };
private:
    void keepalive_loop();

    RegionType ParseRegionFromVehicleConfig(const std::vector<char>& value); 

private:
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::queue<LogUploadTask> queue_;
    std::atomic<bool> stop_flag_{false};
    std::mutex mutex_keepalive_;
    std::condition_variable cv_keepalive_;
    //std::atomic<bool> work_pending_{false};
    //std::thread worker_thread_;
    bool started_{false};
    std::shared_ptr<minieye::tbox::TboxController> tbox_controller_;
    ProcessFn process_fn_;
    int keepalive_ms_;
    std::atomic<bool> uploading_{false};  // 是否正在上传或队列非空
    std::thread keepalive_thread_;        // keep-alive 线程
    bool bInitSuccess_ = false;
    std::shared_ptr<minieye::dolink::ISysInfoInterface> mInterface_=nullptr;
    std::string      vin_;
    std::string      sn_;
    std::string      env_;
    std::string      region_;
    std::string      com_key_{128, '\0'};
    pybind11::object py_log_uploader_impl_class_  = py::none();
    pybind11::object log_uploader_impl_instance_  = py::none();
    bool comm_by_wifi = false;
};