#include "log_upload_dds_subscriber_manager.h"

// -----------------------
// 设置 topic 回调
// -----------------------
void DDSSubscriberManager::set_wifi_callback(
    std::function<void(const IDCU_ADCU::WIFI::WifiStateMsgs::WifiState&)> cb) {
    wifi_callback_ = std::move(cb);
}

void DDSSubscriberManager::set_log_upload_callback(
    std::function<void(const IDCU_ADCU::LogUpload::LogUploadReqMsgs::LogUploadReq&)> cb) {
    log_upload_callback_ = std::move(cb);
}

// -----------------------
// 初始化 DDS-XML Application Creation
// https://community.rti.com/static/documentation/connext-dds/current/doc/api/connext_dds/api_cpp2/group__XMLAppCreationExampleModule.html
// -----------------------
int DDSSubscriberManager::init() {
    try {
        LOG(INFO) << "[DDS] Subscriber initializing...";
        //------ 1) 加载 QoS Provider XML 文件 ------
        rti::core::QosProviderParams provider_params;
        provider_params.url_profile(config_file_);
        rti::core::default_qos_provider_params(provider_params);

        default_provider_ = dds::core::QosProvider::Default();
        if (!default_provider_) return log_error(-1,"default_provider_ ptr is null ,call dds::core::QosProvider::Default() failed ");

        //------ 2) 注册用户类型 ------
        rti::domain::register_type<
            IDCU_ADCU::WIFI::WifiStateMsgs::WifiState>("WifiState_t");
        rti::domain::register_type<
            IDCU_ADCU::LogUpload::LogUploadReqMsgs::LogUploadReq>("LogUploadReq_t");

        //------ 3) 按 XML 配置创建 Participant ------
        //rti::domain::DomainParticipantConfigParams params(1);
        participant_ = default_provider_->extensions()
                           .create_participant_from_config(participant_name_);
        if (!participant_) {
            return log_error(-1, ".create_participant_from_config failed ");
        }

        //------ 4) 查找 DataReader（按名称） ------
        wifi_reader_ = find_reader<IDCU_ADCU::WIFI::WifiStateMsgs::WifiState>(
            "ADCU_Subscriber1::WifiStateReader");
        if (!wifi_reader_.has_value()){
            return log_error(-1,"find wifi_reader_ failed");
        }
        log_upload_reader_ =
            find_reader<IDCU_ADCU::LogUpload::LogUploadReqMsgs::LogUploadReq>(
                "ADCU_Subscriber1::LogUploadReqReader");

        if (!log_upload_reader_.has_value()){
            return log_error(-1,"find log_upload_reader_ failed");
        }

        log_upload_manager_ = std::make_unique<LogUploadManager>();
        log_upload_manager_->init();
        if(!log_upload_manager_->InitSuccess()) {
            LOG(ERROR) << "log_upload_manager_.Init() failed, exit";
            exit(-1);
        }

        //------ 5) 设置 Listener ------
        setup_listeners();

        LOG(INFO) << "[DDS] Subscriber initialized successfully";
        return 0;

    } catch (const std::exception& ex) {
        LOG(ERROR) << "[DDS] Exception during init: " << ex.what();
        return -99;
    } catch (...) {
        LOG(ERROR) << "[DDS] Unknown fatal exception during init";
        return -100;
    }
}

void DDSSubscriberManager::start_log_upload(){
     start_processing_threads();
     log_upload_manager_->start_keepalive();
     log_upload_manager_->worker_loop();
}

void DDSSubscriberManager::stop(){
    stop_processing_threads();
    log_upload_manager_->stop();
}

void DDSSubscriberManager::set_wifi_avaliable(bool wifi_avaliable){
    this->wifi_avaliable_ = wifi_avaliable;
}
bool DDSSubscriberManager::get_wifi_avaliable(){
    return this->wifi_avaliable_;
}


void DDSSubscriberManager::on_wifistate_msgs(const IDCU_ADCU::WIFI::WifiStateMsgs::WifiState& wifi_state){

    auto val = wifi_state.IDCU_WifiCnctSts();
    if( val == IDCU_ADCU::WIFI::WifiStateMsgs::IDCU_WifiCnctSts::VDC_Wifi_Connected 
        ||  val == IDCU_ADCU::WIFI::WifiStateMsgs::IDCU_WifiCnctSts::Other_Wifi_Connected 
    )
    {
        //LOG(INFO)<<"wifi_state="<<static_cast<int>(val);
        set_wifi_avaliable(true);

        //log_upload_manager_->set_wifi_status(true);
    }else{
         //log_upload_manager_->set_wifi_status(false);
         set_wifi_avaliable(false);
    }
}

void DDSSubscriberManager::on_loguploadreq_msgs(
    const IDCU_ADCU::LogUpload::LogUploadReqMsgs::LogUploadReq& log_upload_req) {
    try {
        const std::string json_str = log_upload_req.IDCU_TspLogUploadReq();
        LOG(INFO) << "json_str=" << json_str;

        nlohmann::json j = nlohmann::json::parse(json_str);
        LogUploadTask task;

        // 解析必填字段（这些字段不应为null）
        task.start_time_ms = j.at("startTime").get<long>();
        task.end_time_ms   = j.at("endTime").get<long>();
        task.seq_no        = j.at("seqNo").get<std::string>();

        // 处理选填字段（path和fileName）
        // 使用安全的方式获取选填字符串字段
        auto get_optional_string = [&j](const std::string& field_name) -> std::string {
            if (j.contains(field_name) && !j[field_name].is_null()) {
                return j[field_name].get<std::string>();
            }
            return ""; // 返回空字符串作为默认值
        };

        task.file_name = get_optional_string("fileName");
        task.path      = get_optional_string("path");

        // 验证必填字段是否有效
        if (task.seq_no.empty()) {
            LOG(ERROR) << "[LogUpload] seqNo is empty, discarding task";
            return;
        }

        if (task.start_time_ms >= task.end_time_ms) {
            LOG(ERROR) << "[LogUpload] task.start_time_ms >= task.end_time_ms, discarding task";
            return;
        }

        task.wifi_available = get_wifi_avaliable();
        // 记录任务信息（用于调试）
        LOG(INFO) << "[LogUpload] Parsed task - seqNo: " << task.seq_no
                  << ", startTime: "      << task.start_time_ms
                  << ", endTime: "        << task.end_time_ms
                  << ", wifi_available: " << task.wifi_available
                  << ", fileName: "       << (task.file_name.empty() ? "(empty)" : task.file_name)
                  << ", path: "           << (task.path.empty() ? "(empty)" : task.path);

        if (log_upload_manager_) {
            log_upload_manager_->enqueue(std::move(task));
        } else {
            LOG(ERROR) << "[LogUpload] log_upload_manager_ is null";
        }

    } catch (const nlohmann::json::exception& e) {
        // 专门处理JSON解析异常
        LOG(ERROR) << "[LogUpload] JSON parse error: " << e.what()
                   << ", raw=" << log_upload_req.IDCU_TspLogUploadReq();
    } catch (const std::exception& e) {
        // 处理其他异常
        LOG(ERROR) << "[LogUpload] Unexpected error: " << e.what()
                   << ", raw=" << log_upload_req.IDCU_TspLogUploadReq();
    }
}

// -----------------------
// 设置 Listener
// -----------------------
void DDSSubscriberManager::setup_listeners() {
    //const auto mask =
    //    dds::core::status::StatusMask::data_available() |
    //    dds::core::status::StatusMask::requested_incompatible_qos() |
    //    dds::core::status::StatusMask::subscription_matched() |
    //    dds::core::status::StatusMask::sample_lost() |
    //    dds::core::status::StatusMask::sample_rejected();
    const auto mask =
        dds::core::status::StatusMask::data_available() |
        dds::core::status::StatusMask::subscription_matched() ;

    // Wifi
    if (wifi_reader_.has_value()) {
        wifi_listener_ = std::make_shared<
            ReaderListener<IDCU_ADCU::WIFI::WifiStateMsgs::WifiState,
                           std::function<void(const IDCU_ADCU::WIFI::WifiStateMsgs::WifiState&)>>>(
            [this](const IDCU_ADCU::WIFI::WifiStateMsgs::WifiState& data){
                this->on_wifistate_msgs_queue(data);
            });

        wifi_reader_.value().set_listener(wifi_listener_, mask);
    }

    // LogUpload
    if (log_upload_reader_.has_value()) {
        log_listener_ = std::make_shared<
            ReaderListener<IDCU_ADCU::LogUpload::LogUploadReqMsgs::LogUploadReq,
                           std::function<void(const IDCU_ADCU::LogUpload::LogUploadReqMsgs::LogUploadReq&)>>>(
            [this](const IDCU_ADCU::LogUpload::LogUploadReqMsgs::LogUploadReq& data){
                this->on_loguploadreq_msgs_queue(data);
            });

        log_upload_reader_.value().set_listener(log_listener_, mask);
    }
}

// ----------------------------
// WifiState 入队
// ----------------------------
void DDSSubscriberManager::on_wifistate_msgs_queue(
    const IDCU_ADCU::WIFI::WifiStateMsgs::WifiState& data)
{
    // 将数据推入线程安全队列
    wifi_queue_.push(data);
}

// ----------------------------
// LogUploadReq 入队
// ----------------------------
void DDSSubscriberManager::on_loguploadreq_msgs_queue(
    const IDCU_ADCU::LogUpload::LogUploadReqMsgs::LogUploadReq& data)
{
    // 将数据推入线程安全队列
    logupload_queue_.push(data);
}

void DDSSubscriberManager::process_wifi_queue() {
    while (!stop_flag_) {
        auto data = wifi_queue_.wait_pop();  // 阻塞
        if (stop_flag_) break;
        on_wifistate_msgs(*data);
    }
}

void DDSSubscriberManager::process_logupload_queue() {
    while (!stop_flag_) {
        auto data = logupload_queue_.wait_pop();  // 阻塞
        if (stop_flag_) break;
        on_loguploadreq_msgs(*data);

    }
}

void DDSSubscriberManager::start_processing_threads() {
    stop_flag_ = false;
    wifi_thread_ = std::thread([this]() { process_wifi_queue(); });
    logupload_thread_ = std::thread([this]() { process_logupload_queue(); });
}


void DDSSubscriberManager::stop_processing_threads() {
    stop_flag_ = true;
    wifi_queue_.close();      // 确保 wait_pop 被唤醒
    logupload_queue_.close(); // 同上

    if (wifi_thread_.joinable()) wifi_thread_.join();
    if (logupload_thread_.joinable()) logupload_thread_.join();
}