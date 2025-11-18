#include <glog/logging.h>
#include <csignal>
#include <pybind11/embed.h>
#include "logging.h"
#include "map_config_file_downloader.h"
namespace py = pybind11;

volatile bool gKeep_running = true;

void signal_handler_main(int sig) {
    gKeep_running = false;
}

int main(int argc, char* argv[]) {
    py::scoped_interpreter guard{};  // Python 初始化
    // --- Step 1: 初始化 Glog ---
    const std::string app_name = "odd_blacklist_downloader";
    const std::string log_dir = "/log/qcraft";
    FLAGS_logtostderr     = false;
    FLAGS_alsologtostderr = false;
    FLAGS_log_prefix      = false;
    FLAGS_max_log_size    = 10;  // 10MB
    FLAGS_stop_logging_if_full_disk = true;
    google::InitGoogleLogging(app_name.c_str());


    // 单例 sink，注意这里不要调用构造函数
    auto& sink = glog_python_logging::DailyRollingLogSink::Instance(app_name, log_dir);
    google::AddLogSink(&sink);
    // 绑定 Python logging 到 glog
    LOG(INFO) << "[LOG INIT] Glog initialized, log file: " << sink.CurrentLogFile();


    // --- Step 2: 初始化信号处理 ---
    std::signal(SIGINT, signal_handler_main);
    std::signal(SIGTERM, signal_handler_main);
    // --- Step 4: 启动业务逻辑 ---
    LOG(INFO) << "Starting map_config_file_downloader...";

    MapConfigFileDownloaderWrapper downloader;
    downloader.Init();

    while (!downloader.InitSuccess() && gKeep_running) {
        LOG(WARNING) << "downloader.Init() failed, waiting 120s to retry Init";
        std::this_thread::sleep_for(std::chrono::seconds(120));
        downloader.Init();
    }

    if (!gKeep_running) {
        LOG(INFO) << "Terminated before initialization succeeded.";
    } else {
        LOG(INFO) << "downloader.Init() success";
        downloader.start();
        downloader.cleanup();
    }

    // --- Step 5: 清理 glog ---
    google::RemoveLogSink(&sink);
    google::ShutdownGoogleLogging();
    return 0;
}

