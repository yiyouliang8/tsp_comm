
#include "log_upload_dds_subscriber_manager.h"
namespace py = pybind11;

// 全局 DDSSubscriberManager 指针，供 signal handler 使用
std::shared_ptr<DDSSubscriberManager> g_dds_manager = nullptr;

void signal_handler(int /*sig*/) {
    if (g_dds_manager) {
        g_dds_manager->stop();
    }
}

int main(int argc, char *argv[]) {

    py::scoped_interpreter guard{};  // Python 初始化
    //py::initialize_interpreter();   // 手动初始化不自动持有 GIL
    // --- Step 1: 初始化 Glog ---
    const std::string app_name = "log_uploader";
    const std::string log_dir = "/log/rox";
    FLAGS_logtostderr     = false;
    FLAGS_alsologtostderr = false;
    FLAGS_log_prefix      = false;
    //FLAGS_max_log_size    = 10;  // 10MB
    FLAGS_stop_logging_if_full_disk = true;
    google::InitGoogleLogging(app_name.c_str());

    // 单例 sink，注意这里不要调用构造函数
    auto& sink = glog_python_logging::DailyRollingLogSink::Instance(app_name, log_dir);
    google::AddLogSink(&sink);
    // 绑定 Python logging 到 glog
    LOG(INFO) << "[LOG INIT] Glog initialized, log file: " << sink.CurrentLogFile();

    /* Uncomment this to turn on additional logging    
    rti::config::Logger::instance().verbosity(rti::config::Verbosity::STATUS_ALL);
    rti::config::Logger::instance().print_format(rti::config::PrintFormat::VERBOSE_TIMESTAMPED);
    rti::config::Logger::instance().verbosity_by_category(rti::config::LogCategory::ALL_CATEGORIES);
    */
    // 设置 signal handler
    signal(SIGINT,  signal_handler);
    signal(SIGTERM, signal_handler);

    dds::core::StringSeq config_files = {std::string("/app/qcraft/external/rtidds_rox/log_upload_dds.xml")};
    g_dds_manager = std::make_shared<DDSSubscriberManager>(config_files,
                                                          "ADCU::ADCU_external_DomainParticipant");

    if (g_dds_manager->init() != 0) {
        LOG(ERROR) << "[MAIN] DDSSubscriberManager init failed";
        return -1;
    }
    LOG(INFO) << "g_dds_manager->init() success" ;

    g_dds_manager->start_log_upload();


    // 阻塞直到收到 SIGINT 或 SIGTERM
    //g_dds_manager->wait_for_shutdown();

    google::RemoveLogSink(&sink);
    google::ShutdownGoogleLogging();
}


