#include "log_upload_manager.h"

LogUploadManager::LogUploadManager() : keepalive_ms_(200) {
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

    if (log_uploader_impl_instance_.is_none()) {
        LOG(ERROR) << "[C++] log_uploader_impl_instance_ invalid" ;
        return -1;
    }

    try {
        // 调用 Python 函数
        auto result = log_uploader_impl_instance_.attr("upload_logs")(
            task.start_time_ms,
            task.end_time_ms,
            task.file_name,
            task.path,
            task.seq_no
        );

        return 0;   // upload_logs 返回 None，C++ 认为成功
    }
    catch (py::error_already_set &e) {
        LOG(ERROR) << "[C++] Python exception: " << e.what();
        return -1;
    }

    return 0;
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
    LOG(INFO)<<"mInterface_->GetVehicleConfiguration value = "<<vectorToASCIIString(value);

    RegionType sales_region = ParseRegionFromVehicleConfig(value);
    region_ = (sales_region == RegionType::Domestic) ? "domestic" :"foreign";

    LOG(INFO) << "vin_        = " << vin_ << "\n"
              << "sn_         = " << sn_ << "\n"
              << "com_key_    = " << com_key_ << "\n"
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
        LOG(INFO) << "[C++] Downloader 实例创建成功";
    } catch (const py::error_already_set& e) {
        LOG(ERROR) << "[C++] Python 初始化失败: " << e.what();
        return -1;
    }

    bInitSuccess_ = true;
    LOG(INFO) << "LogUploadManager Init() Success";
    return 0;
}

LogUploadManager::~LogUploadManager() {
    stop();
}

void LogUploadManager::start() {
    std::lock_guard<std::mutex> lk(mutex_);
    if (started_) return;
    stop_flag_.store(false);
    worker_thread_ = std::thread(&LogUploadManager::worker_loop, this);
    // ---- 启动 keep-alive 线程 ----
    keepalive_thread_ = std::thread(&LogUploadManager::keepalive_loop, this);
    started_ = true;
}

void LogUploadManager::stop() {
    {
        std::lock_guard<std::mutex> lk(mutex_);
        if (!started_) return;
        stop_flag_.store(true);
    }
    cv_.notify_all();
    if (worker_thread_.joinable()) worker_thread_.join();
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
}

bool LogUploadManager::InitSuccess(){
    return bInitSuccess_;
}

void LogUploadManager::worker_loop() {
    LOG(INFO) << "[LogUploadManager] worker started";
    while (!stop_flag_.load()) {
        LogUploadTask task;
        {
            std::unique_lock<std::mutex> lk(mutex_);
            cv_.wait(lk, [this]() { return stop_flag_.load() || !queue_.empty(); });

            if (stop_flag_.load() && queue_.empty()) break;
            if (queue_.empty()) continue;

            // ---- 有任务，表示上传开始 ----
            uploading_.store(true);

            task = std::move(queue_.front());
            queue_.pop();
        }

        LOG(INFO) << "[LogUploadManager] processing seqNo=" << task.seq_no;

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
        }

        if (no_more_tasks) {
            uploading_.store(false);  // 所有任务已完成
        }

        if (rc == 0)
            LOG(INFO) << "[LogUploadManager] upload success seqNo=" << task.seq_no;
        else
            LOG(ERROR) << "[LogUploadManager] upload failed seqNo=" << task.seq_no << " rc=" << rc;
    }
}

void LogUploadManager::keepalive_loop() {
    LOG(INFO) << "[LogUploadManager] keepalive thread started";

    bool last_state = false;   // 上一次 uploading_ 的值
    while (!stop_flag_.load()) {
        bool uploading = uploading_.load();

        if (uploading) {
            // ---- 上传中，周期 keep-alive ----
            if (tbox_controller_) {
                try { tbox_controller_->SetTboxWakeupEnabled(true); } catch (...) {}
            }
            last_state = true;
            std::this_thread::sleep_for(std::chrono::milliseconds(keepalive_ms_));
        } else {
            // ---- 上传已经结束 ----
            if (last_state) {
                // 只调用一次 false
                if (tbox_controller_) {
                    try { tbox_controller_->SetTboxWakeupEnabled(false); } catch (...) {}
                }
                last_state = false;
            }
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
