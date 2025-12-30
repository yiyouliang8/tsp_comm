#include "log_upload_manager.h"

LogUploadManager::LogUploadManager() : keepalive_ms_(500) {
    process_fn_ = [this](const LogUploadTask& task) {
        return this->process_log_upload_impl(task);
    };

    try {
        py::gil_scoped_acquire gil;

        // 1️设置 Python 模块路径
        py::module sys = py::module::import("sys");
        py::print(sys.attr("path"));
        // 2️导入 Nuitka 编译生成的 .so 模块
        // 注意 import 时只用模块名，不带 .so 后缀
        py::module log_uploader_impl_module = py::module::import("log_uploader_impl");

        // 3️获取 Python 类
        py_log_uploader_impl_class_ = log_uploader_impl_module.attr("LogUploaderImpl");
    } catch (const py::error_already_set &e) {
        LOG(ERROR) << "[C++] Python import/init error: " << e.what();
        py_log_uploader_impl_class_ = py::none();
    } catch (...) {
        LOG(ERROR) << "[C++] Unknown error when importing Python module\n";
        py_log_uploader_impl_class_ = py::none();
    }
}

std::string LogUploadManager::vectorToASCIIString(const std::vector<char>& data) {
    std::string result;
    for (char c : data) {
        if (std::isprint(static_cast<unsigned char>(c))) { // 只保留可打印字符
            result += c;
        }
    }
    return result;
}

std::string LogUploadManager::vectorToHexString(const std::vector<char>& data) {
    std::ostringstream oss;
    oss << std::hex << std::setfill('0');

    for (auto byte : data) {
        // 转换为 unsigned，避免 char 被解释为字符
        oss << std::setw(2) << static_cast<int>(static_cast<unsigned char>(byte));
    }
    return oss.str();
}

int LogUploadManager::process_log_upload_impl(const LogUploadTask& task) {
    LOG(INFO) << "[process_log_upload_impl] processing seqNo=" << task.seq_no;

    // 快速防御
    if (log_uploader_impl_instance_.is_none()) {
        LOG(ERROR) << "[C++] log_uploader_impl_instance_ invalid (none)";
        return -1;
    }

    int result = -1;
    
    // 使用独立的GIL作用域
    {
        py::gil_scoped_acquire gil;
        
        try {
            log_uploader_impl_instance_.attr("set_wifi_status")(task.wifi_available);

            // 调用Python函数 - 使用call_guard确保GIL
            py::object py_result = log_uploader_impl_instance_.attr("upload_logs")(
                task.start_time_ms,
                task.end_time_ms,
                task.file_name,
                task.path,
                task.seq_no
            );
            
            // 如果Python函数有返回值，可以在这里处理
            result = 0; // 假设成功
            
        } catch (const py::error_already_set &e) {
            LOG(ERROR) << "[C++] Python exception during upload_logs: " << e.what();
            try {
                py::object tb = py::module::import("traceback").attr("format_exc")();
                std::string tb_str = std::string(py::str(tb));
                LOG(ERROR) << "[C++] Python traceback:\n" << tb_str;
            } catch (...) {
                // 忽略traceback获取失败
            }
            result = -1;
        } catch (const std::exception &e) {
            LOG(ERROR) << "[C++] C++ exception: " << e.what();
            result = -1;
        }
    } // GIL自动释放
    
    return result;
}

void LogUploadManager::set_wifi_status(bool wifi_available){
    // 快速防御
    if (log_uploader_impl_instance_.is_none()) {
        LOG(ERROR) << "[C++] log_uploader_impl_instance_ invalid (none)";
        return ;
    }
    //LOG(INFO) << "[DEBUG] about to try";

    // 1) 获取 GIL（必须在任何线程里调用 Python 前获取）
    //LOG(INFO) << "[DEBUG] about to acquire GIL";
    py::gil_scoped_acquire gil;
    //LOG(INFO) << "[DEBUG] acquired GIL";
 
    LOG(INFO) << "[process_log_upload_impl] begin call set_wifi_status";

    py::object result = py::none();
    try {
        //log_uploader_impl_instance_.attr("wifi_available") = py::bool_(wifi_available);
        log_uploader_impl_instance_.attr("set_wifi_status")(wifi_available);
        LOG(INFO) << "[C++] wifi_available set to: " << wifi_available;
    } catch (const py::error_already_set &e_call) {
        // 捕获 Python 调用抛出的异常，打印详细 traceback
        LOG(ERROR) << "[C++] Python exception during set_wifi_status: " << e_call.what();
        try {
            py::object tb = py::module::import("traceback").attr("format_exc")();
            std::string tb_str = std::string(py::str(tb));
            LOG(ERROR) << "[C++] Python traceback:\n" << tb_str;
        } catch (const std::exception &ex) {
            LOG(ERROR) << "[C++] Failed to fetch Python traceback: " << ex.what();
        }
        return;
    }
}


int LogUploadManager::init(){
    LOG(INFO) << "begin LogUploadManager Init() ";
    bInitSuccess_ = false;
    tbox_controller_ = minieye::tbox::TboxController::GetInstance();
    if(!tbox_controller_){
        LOG(INFO)<<"tbox_controller_ ptr is null , call minieye::tbox::TboxController::GetInstance() failed";
        return -1;
    }

    mInterface_ = minieye::dolink::ISysInfoInterface::GetInstance();
    if (!mInterface_) {
        LOG(ERROR) << "ISysInfoInterface::GetInstance() failed";
        return -1;
    }
    if (mInterface_->Init() != 0) {
        LOG(ERROR) << "init failed";
        return -1;
    }

    std::vector<char> value(128);
    int iRet = mInterface_->GetSN(value);
    if (iRet != 0) {
        LOG(ERROR) << "GetSN failed\n"; 
        return -1; 
    }
    sn_ = vectorToASCIIString(value);
    
    memset(value.data(), 0, value.size());
    iRet = mInterface_->GetVIN(value);
    if (iRet != 0) { 
        LOG(ERROR) << "GetVIN failed\n"; 
        return -1; 
    }
    vin_ = vectorToASCIIString(value);

    uint8_t type = 3;
    iRet = mInterface_->GetEnvInfo(type);
    if (iRet != 0) { 
        LOG(ERROR) << "GetEnvInfo failed\n"; 
        return -1; 
    }
    LOG(INFO)<<"env type="<<static_cast<int>(type);
    env_ = (type == static_cast<uint8_t>(Env::P)) ? "p" :
           (type == static_cast<uint8_t>(Env::PP)) ? "pp" : "qa";

    uint64_t valid_utc = 0;
    memset(value.data(), 0, value.size());
    iRet = mInterface_->GetCommunicationToken(value, valid_utc);
    if (iRet != 0) { 
        LOG(ERROR) << "GetCommunicationToken failed\n"; 
        return -1; 
    }
    //valid_utc 过期判断
    com_key_ = vectorToHexString(value);

    memset(value.data(), 0, value.size());
    iRet = mInterface_->GetVehicleConfiguration(value);
    if (iRet != 0) { 
        LOG(ERROR) << "GetVehicleConfiguration failed\n"; 
        return -1; 
    }
    LOG(INFO)<<"mInterface_->GetVehicleConfiguration value = "<<vectorToHexString(value);

    RegionType sales_region = ParseRegionFromVehicleConfig(value);
    region_ = (sales_region == RegionType::Domestic) ? "domestic" :"foreign";

    LOG(INFO) << "vin_        = " << vin_ << "\n"
              << "sn_         = " << sn_ << "\n"
              //<< "com_key_    = " << com_key_ << "\n"
              << "env_        = " << env_ << "\n"
              << "region_     = " << region_;

    log_uploader_impl_instance_ = py::none();
    if (py_log_uploader_impl_class_.is_none()) {
        LOG(ERROR) << "[C++] py_log_uploader_impl_class_ invalid — call .\n";
        return -1;
    }
    // 创建 Python 类实例
    try {
        py::gil_scoped_acquire gil;
        // 使用位置参数实例化 Python 类
        log_uploader_impl_instance_ = py_log_uploader_impl_class_(vin_, sn_, com_key_, env_, region_);
        LOG(INFO) << "[C++] Downloader py_log_uploader_impl_class_ create sucessfull";
    } catch (const py::error_already_set& e) {
        LOG(ERROR) << "[C++] Python py_log_uploader_impl_class_ create failed " << e.what();
        return -1;
    }

    bInitSuccess_ = true;
    LOG(INFO) << "LogUploadManager Init() Success";
    return 0;
}

LogUploadManager::~LogUploadManager() {
    stop();
}

void LogUploadManager::start_keepalive() {
    std::lock_guard<std::mutex> lk(mutex_);
    if (started_) return;
    stop_flag_.store(false);

    keepalive_thread_ = std::thread(&LogUploadManager::keepalive_loop, this);
    started_ = true;
}

void LogUploadManager::stop() {
    // 先通知 worker/主循环退出
    {
        std::lock_guard<std::mutex> lk(mutex_);
        if (!started_) return;
        stop_flag_.store(true);
        cv_.notify_all();            // 唤醒 worker
    }

    {
        std::lock_guard<std::mutex> lk(mutex_keepalive_);
        cv_keepalive_.notify_all();
    }
    if (keepalive_thread_.joinable()) keepalive_thread_.join();

    // 任务全部停止后，再关一次
    if (tbox_controller_) {
        try { tbox_controller_->SetTboxWakeupEnabled(false); } catch (...) {}
    }

    started_ = false;
}

void LogUploadManager::enqueue(LogUploadTask task) {
    {
        std::lock_guard<std::mutex> lk(mutex_);
        queue_.push(std::move(task));
    }
    cv_.notify_one();
    cv_keepalive_.notify_one();

}

bool LogUploadManager::InitSuccess(){
    return bInitSuccess_;
}

std::string LogUploadManager::timestampToReadable(long long timestamp_ms){
    // 将毫秒转换为秒和纳秒
    auto seconds = timestamp_ms / 1000;
    auto milliseconds = timestamp_ms % 1000;
    
    // 转换为time_t
    std::time_t time = static_cast<time_t>(seconds);
    
    // 转换为tm结构
    std::tm tm_time;
    
    // 使用线程安全的localtime_r（POSIX）或localtime_s（Windows）
#ifdef _WIN32
    localtime_s(&tm_time, &time);
#else
    localtime_r(&time, &tm_time);
#endif

    // 格式化输出
    std::ostringstream oss;
    oss << std::put_time(&tm_time, "%Y%m%d %H%M%S");
    
    // 如果需要包含毫秒，可以这样：
    // oss << std::put_time(&tm_time, "%Y%m%d %H%M%S") 
    //     << "." << std::setfill('0') << std::setw(3) << milliseconds;

    return oss.str();
}

void LogUploadManager::worker_loop() {
    LOG(INFO) << "[LogUploadManager] worker started";
    uploading_.store(false);
    while (!stop_flag_.load()) {
        LogUploadTask task;
        {
            std::unique_lock<std::mutex> lk(mutex_);
            // 使用500ms超时等待，避免永久阻塞
            if (!cv_.wait_for(lk, std::chrono::milliseconds(500), 
                [this]() { return stop_flag_.load() || !queue_.empty(); })) {
                // 超时，检查是否需要继续
                if (stop_flag_.load()) break;
                continue; // 继续等待
            }

            if (stop_flag_.load() && queue_.empty()) break;
            if (queue_.empty()) continue;

            // ---- 有任务，表示上传开始 ----
            uploading_.store(true);
            task = std::move(queue_.front());
            queue_.pop();
        }

        LOG(INFO) << "[LogUploadManager] processing seqNo        =" << task.seq_no;
        LOG(INFO) << "[LogUploadManager] processing start_time_ms=" << timestampToReadable(task.start_time_ms);
        LOG(INFO) << "[LogUploadManager] processing end_time_ms  =" << timestampToReadable(task.end_time_ms);

        int rc = -1;
        try {
            if (process_fn_) rc = process_fn_(task);
        } catch (...) {
            rc = -1;
            LOG(ERROR) << "process_fn_ call exception upload  seqNo=" << task.seq_no;
        }

        LOG(INFO) << "[LogUploadManager] upload done seqNo=" << task.seq_no;
        // ---- 检查是否还有剩余任务 ----
        bool no_more_tasks = false;
        {
            std::lock_guard<std::mutex> lk(mutex_);
            no_more_tasks = queue_.empty();
            LOG(INFO) << "[LogUploadManager] no_more_tasks=" << no_more_tasks;
        }

        if (no_more_tasks) {
            uploading_.store(false);
            cv_keepalive_.notify_one();
        }

        if (rc == 0)
            LOG(INFO) << "[LogUploadManager] upload success seqNo=" << task.seq_no;
        else
            LOG(ERROR) << "[LogUploadManager] upload failed seqNo=" << task.seq_no << " rc=" << rc;
    }
}

void LogUploadManager::keepalive_loop() {
    LOG(INFO) << "[LogUploadManager] keepalive thread started";

    while (!stop_flag_.load()) {
        {
            std::unique_lock<std::mutex> lk(mutex_keepalive_);
            // 等待触发条件
            cv_keepalive_.wait(lk, [this] {
                return stop_flag_.load() || uploading_.load() || !queue_.empty();
            });
           if (stop_flag_.load()) break;
        }

        //LOG(INFO) << "[LogUploadManager] keepalive: enter active-mode (periodic true)";

        // ====== 阶段 1：只要任务没结束就周期性发送 true ======
        while (!stop_flag_.load()) {
            bool active = uploading_.load() || !queue_.empty();
            if (active) {
                // 周期 true
                if (tbox_controller_) {
                    try { tbox_controller_->SetTboxWakeupEnabled(true); } catch (...) {}
                }
                //LOG(INFO) << "[LogUploadManager] send SetTboxWakeupEnabled true";
                std::this_thread::sleep_for(std::chrono::milliseconds(keepalive_ms_));
                continue;   // 继续 active 模式
            }

            // ===== 任务全部结束：进入 5 秒延时 keepalive(true) =====
            LOG(INFO) << "[LogUploadManager] tasks finished, keepalive +5s";

            auto t_end = std::chrono::steady_clock::now() + std::chrono::seconds(5);
            while (std::chrono::steady_clock::now() < t_end && !stop_flag_.load()) {
                if (tbox_controller_) {
                    try { tbox_controller_->SetTboxWakeupEnabled(true); } catch (...) {}
                }
                LOG(INFO) << "[LogUploadManager] send SetTboxWakeupEnabled true,delay send  for 5 seconds";
                std::this_thread::sleep_for(std::chrono::milliseconds(keepalive_ms_));
            }

            // ===== 最终发送 false =====
            LOG(INFO) << "[LogUploadManager] sending final keepalive=false";

            if (tbox_controller_) {
                try { tbox_controller_->SetTboxWakeupEnabled(false); } catch (...) {}
            }
            break;
        }
    }

    LOG(INFO) << "[LogUploadManager] keepalive thread exiting";
}


LogUploadManager::RegionType LogUploadManager::ParseRegionFromVehicleConfig(const std::vector<char>& value) {
    // 必须先检查长度
    if (value.size() < 2) {
        LOG(ERROR) << "RegionType::Invalid  VehicleConfig length < 2, actual size = " << value.size();
        return LogUploadManager::RegionType::Invalid;
    }
    uint8_t byte2 = static_cast<uint8_t>(value[1]);
    // 取低 6 bit (b5~b0)
    uint8_t region_code = byte2 & 0x3F;

    switch (region_code) {
        case 0x00:
            LOG(INFO)<<"RegionType::Domestic";
            return LogUploadManager::RegionType::Domestic;
        case 0x01: 
            LOG(INFO)<<"RegionType::MiddleEast";
            return RegionType::MiddleEast;
        case 0x02:
            LOG(INFO)<<"RegionType::CentralAsia";
            return LogUploadManager::RegionType::CentralAsia;
        default:
            LOG(INFO)<<"RegionType::ReservedRange";
            return LogUploadManager::RegionType::ReservedRange;   // 0x03 ~ 0x3F
    }
}
