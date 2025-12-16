
#include "log_upload_dds_subscriber_manager.h"
#include <getopt.h>
namespace py = pybind11;

// 全局 DDSSubscriberManager 指针，供 signal handler 使用
std::shared_ptr<DDSSubscriberManager> g_dds_manager = nullptr;

void signal_handler(int /*sig*/) {
    if (g_dds_manager) {
        g_dds_manager->stop();
    }
}


// 显示帮助信息
void print_usage(const char* program_name) {
    std::cout << "Usage: " << program_name << " [OPTIONS]\n"
              << "Options:\n"
              << "  -c, --config FILE    Path to DDS XML configuration file\n"
              << "                       (default: /app/qcraft/external/rtidds_rox/log_upload_dds.xml)\n"
              << "  -l, --log-dir DIR    Directory for log files\n"
              << "                       (default: /log/rox)\n"
              << "  -a, --app-name NAME  Application name for logging\n"
              << "                       (default: log_uploader)\n"
              << "  -h, --help           Display this help message\n"
              << "\nExample:\n"
              << "  " << program_name << " --config /opt/config/custom_dds.xml --log-dir /var/log/myapp\n";
}

// 定义全局配置结构体
struct AppConfig {
    std::string config_file = "/app/qcraft/external/rox_tsp_comm_sdk/log_upload_dds.xml";
    std::string log_dir = "/log/rox";
    std::string app_name = "log_uploader";
    std::string participant_name = "ADCU::ADCU_external_DomainParticipant";
};

// 解析命令行参数
AppConfig parse_arguments(int argc, char* argv[]) {
    AppConfig config;

    static struct option long_options[] = {
        {"config",           required_argument, 0, 'c'},
        {"log-dir",          required_argument, 0, 'l'},
        {"app-name",         required_argument, 0, 'a'},
        {"participant-name", required_argument, 0, 'p'},
        {"help",             no_argument,       0, 'h'},
        {0, 0, 0, 0}
    };

    int option_index = 0;
    int c;

    while ((c = getopt_long(argc, argv, "c:l:a:p:h", long_options, &option_index)) != -1) {
        switch (c) {
            case 'c':
                config.config_file = optarg;
                break;
            case 'l':
                config.log_dir = optarg;
                break;
            case 'a':
                config.app_name = optarg;
                break;
            case 'p':
                config.participant_name = optarg;
                break;
            case 'h':
                print_usage(argv[0]);
                exit(0);
            case '?':
                // getopt_long 已经打印了错误信息
                exit(1);
            default:
                abort();
        }
    }

    // 检查剩余的非选项参数（如果有需要的话）
    if (optind < argc) {
        std::cerr << "Non-option arguments: ";
        while (optind < argc) {
            std::cerr << argv[optind++] << " ";
        }
        std::cerr << std::endl;
        print_usage(argv[0]);
        exit(1);
    }

    return config;
}

int main(int argc, char *argv[]) {

    // 解析命令行参数
    AppConfig config = parse_arguments(argc, argv);
    // 验证配置文件是否存在
    std::ifstream config_file(config.config_file);
    if (!config_file.good()) {
        std::cerr << "Error: Config file does not exist or is not readable: " 
                  << config.config_file << std::endl;
        LOG(INFO) <<"Error: Config file does not exist or is not readable: " << config.config_file;
        return -1;
    }

    py::scoped_interpreter guard{};  // Python 初始化
    //py::initialize_interpreter();   // 手动初始化不自动持有 GIL
    // --- Step 1: 初始化 Glog ---
    const std::string app_name = "log_uploader";
    const std::string log_dir = "/log/rox";
    FLAGS_logtostderr     = false;
    FLAGS_alsologtostderr = false;
    FLAGS_log_prefix      = false;
    FLAGS_log_dir         = "";

    //FLAGS_max_log_size    = 10;  // 10MB
    FLAGS_stop_logging_if_full_disk = true;
    google::InitGoogleLogging(app_name.c_str());
    // 禁用所有默认输出
    google::SetLogDestination(google::GLOG_INFO, "");
    google::SetLogDestination(google::GLOG_WARNING, "");
    google::SetLogDestination(google::GLOG_ERROR, "");
    google::SetLogDestination(google::GLOG_FATAL, "");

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

    LOG(INFO) << "[LOG INIT] Glog initialized";
    LOG(INFO) << "[CONFIG] App Name: " << config.app_name;
    LOG(INFO) << "[CONFIG] Log Directory: " << config.log_dir;
    LOG(INFO) << "[CONFIG] DDS Config File: " << config.config_file;
    LOG(INFO) << "[CONFIG] Participant Name: " << config.participant_name;
    LOG(INFO) << "[LOG INIT] Log file: " << sink.CurrentLogFile();

    dds::core::StringSeq config_files = {{config.config_file}};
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


