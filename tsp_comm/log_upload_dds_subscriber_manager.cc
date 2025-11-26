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
// 初始化 DDS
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
        while (!log_upload_manager_->InitSuccess()) {
            LOG(WARNING) << "log_upload_manager_.Init() failed, waiting 120s to retry Init";
            std::this_thread::sleep_for(std::chrono::seconds(120));
            log_upload_manager_->init();;
        }

        log_upload_manager_->start();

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

// 阻塞直到 shutdown()
void DDSSubscriberManager::wait_for_shutdown() {
    std::unique_lock<std::mutex> lock(cv_mutex_);
    cv_.wait(lock, [this]() { return stop_flag_.load(); });
}

void DDSSubscriberManager::shutdown() {
    stop_flag_.store(true);
    if (log_upload_manager_) {
        log_upload_manager_->stop();
    }
    cv_.notify_all();
}

void DDSSubscriberManager::on_wifistate_msgs(const IDCU_ADCU::WIFI::WifiStateMsgs::WifiState& wifi_state){
    std::string current_gw = get_current_default_gateway();
    bool connected = false;
    auto val = wifi_state.IDCU_WifiCnctSts();
    if( val == IDCU_ADCU::WIFI::WifiStateMsgs::IDCU_WifiCnctSts::VDC_Wifi_Connected 
        ||  val == IDCU_ADCU::WIFI::WifiStateMsgs::IDCU_WifiCnctSts::Other_Wifi_Connected 
    ){
        connected = true;
    }

    std::string target_gw = connected ? eth06_gateway_ : default_gateway_;
    if (current_gw != target_gw) {
        std::string cmd = "ip route replace default via " + target_gw;
        LOG(INFO) << "Switching default gateway -> " << target_gw;
        system(cmd.c_str());
    }
}

void DDSSubscriberManager::on_loguploadreq_msgs(
    const IDCU_ADCU::LogUpload::LogUploadReqMsgs::LogUploadReq& log_upload_req){
    try {
        const std::string json_str = log_upload_req.IDCU_TspLogUploadReq();
        nlohmann::json j = nlohmann::json::parse(json_str);
        LogUploadTask task;
        task.start_time_ms = j.at("startTime").get<long>();
        task.end_time_ms   = j.at("endTime").get<long>();
        task.file_name     = j.value("fileName", std::string{});
        task.path          = j.value("path", std::string{});
        task.seq_no        = j.at("seqNo").get<std::string>();
        if (log_upload_manager_) log_upload_manager_->enqueue(std::move(task));
    } catch (const std::exception& e) {
        LOG(ERROR) << "[LogUpload] JSON parse error: " << e.what()
                   << ", raw=" << log_upload_req.IDCU_TspLogUploadReq();
    }
}

// -----------------------
// 设置 Listener
// -----------------------
void DDSSubscriberManager::setup_listeners() {
    const auto mask =
        dds::core::status::StatusMask::data_available() |
        dds::core::status::StatusMask::requested_incompatible_qos() |
        dds::core::status::StatusMask::subscription_matched() |
        dds::core::status::StatusMask::sample_lost() |
        dds::core::status::StatusMask::sample_rejected();

    // Wifi
    if (wifi_reader_.has_value()) {
        wifi_listener_ = std::make_shared<
            ReaderListener<IDCU_ADCU::WIFI::WifiStateMsgs::WifiState,
                           std::function<void(const IDCU_ADCU::WIFI::WifiStateMsgs::WifiState&)>>>(
            [this](const IDCU_ADCU::WIFI::WifiStateMsgs::WifiState& data){
                this->on_wifistate_msgs(data);
            }, true);

        wifi_reader_.value().set_listener(wifi_listener_, mask);
    }

    // LogUpload
    if (log_upload_reader_.has_value()) {
        log_listener_ = std::make_shared<
            ReaderListener<IDCU_ADCU::LogUpload::LogUploadReqMsgs::LogUploadReq,
                           std::function<void(const IDCU_ADCU::LogUpload::LogUploadReqMsgs::LogUploadReq&)>>>(
            [this](const IDCU_ADCU::LogUpload::LogUploadReqMsgs::LogUploadReq& data){
                this->on_loguploadreq_msgs(data);
            }, true);

        log_upload_reader_.value().set_listener(log_listener_, mask);
    }
}
