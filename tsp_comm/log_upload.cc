/*  rti dds 库目录  
    export LD_LIBRARY_PATH=$LD_LIBRARY_PATH：/app/qcraft/external/rtidds_j6_rox
*/

/*这是C的api接口千万不要和modern C++接口一起混用
https://community.rti.com/kb/how-do-i-use-traditional-c-and-modern-c-apis-same-application
*/
//#include "ndds/ndds_cpp.h"
#include <dds/dds.hpp>
//#include "dds/core/QosProvider.hpp"
#include "dds/core/ddscore.hpp"
#include "dds/sub/DataReader.hpp"
#include "dds/sub/find.hpp"
#include "dds/pub/DataWriter.hpp"
#include "dds/pub/find.hpp"
#include "rti/config/Logger.hpp"
#include "log_upload.hpp"
#include <functional>
#include <memory>
#include <exception>
#include "logging.h"
#include <mutex>
#include <condition_variable>
#include <atomic>
#include <optional>
#include <csignal>
#include <thread>
#include <queue>
//https://github.com/nlohmann/json
#include "nlohmann/json.hpp"
#include "tbox_ctrl/TboxController.h"
#include "libSysInfo/ISysInfoInterface.h"
#include <pybind11/pybind11.h>
#include <pybind11/embed.h>
namespace py = pybind11;
/*
file:///C:/Users/youliang.yi/Desktop/yyl/RTI_Conext_DDS/rti/rti_connext_dds-6.1.2/doc/manuals/connext_dds_professional/code_generator/users_manual/index.htm#code_generator/users_manual/CommandLineArgs.htm#-example3

rtiddsgen -language c++11 -example armv8Linux4gcc7.3.0  idl/log_upload.idl

/app/qcraft/external/rtidds_rox/log_upload_dds.xml

*/

template <typename T, typename CALLBACK_FN>
class ReaderListener 
    : public dds::sub::NoOpDataReaderListener<T>,
      public std::enable_shared_from_this<ReaderListener<T, CALLBACK_FN>> // 修复 shared_from_this
{
public:
    explicit ReaderListener(CALLBACK_FN cb, bool thread_safe = false)
        : callback_(std::move(cb)), use_lock_(thread_safe) 
    {
        last_status_log_time_ = std::chrono::steady_clock::now();
    }

    // 使用异步队列（自行提供线程执行环境）
    void SetAsyncExecutor(std::function<void(std::function<void()>)> executor) {
        async_executor_ = std::move(executor);
    }

protected:
    /*------------------------------------------
     *              on_data_available
     *------------------------------------------*/
    void on_data_available(dds::sub::DataReader<T>& reader) override 
    {
        try {
            dds::sub::LoanedSamples<T> samples = reader.take();

            for (const auto& sample : samples) {
                if (!sample.info().valid()) {
                    continue;
                }

                if (async_executor_) {
                    // 异步回调版本
                    auto self = this->shared_from_this();
                    async_executor_([self, data = sample.data()] {
                        self->SafeCallback(data);
                    });
                } else {
                    // 直接调用（可选加锁）
                    SafeCallback(sample.data());
                }
            }

            //PrintReaderStatusIfNeeded(reader);

        } catch (const std::exception& e) {
            LOG(ERROR) << "[DDS ERROR] Exception in on_data_available: " << e.what();
        } catch (...) {
            LOG(ERROR) << "[DDS ERROR] Unknown exception in on_data_available.";
        }
    }

    /*------------------------------------------
     *         QoS 不兼容
     *------------------------------------------*/
    void on_requested_incompatible_qos(
        dds::sub::DataReader<T>& reader,
        const dds::core::status::RequestedIncompatibleQosStatus& status) override 
    {
        LOG(ERROR) << "[DDS ERROR] Incompatible QoS:"
                   << " topic=" << reader.topic_description().name()
                   << " policy=" << status.last_policy_id()
                   << " total=" << status.total_count();
    }

    /*------------------------------------------
     *         Reader 匹配成功
     *------------------------------------------*/
    void on_subscription_matched(
        dds::sub::DataReader<T>& reader,
        const dds::core::status::SubscriptionMatchedStatus& status) override 
    {
        LOG(INFO) << "[DDS] Subscription matched:"
                  << " topic=" << reader.topic_description().name()
                  << " current_count=" << status.current_count()
                  << " total=" << status.total_count();
    }

    /*------------------------------------------
     *         Sample Lost (不丢包排查)
     *------------------------------------------*/
    void on_sample_lost(
        dds::sub::DataReader<T>& reader,
        const dds::core::status::SampleLostStatus& status) override 
    {
        LOG(ERROR) << "[DDS ERROR] Sample lost:"
                   << " topic=" << reader.topic_description().name()
                   << " total=" << status.total_count()
                   << " reason=" << SampleLostReasonToStr(status->last_reason());
    }

    /*------------------------------------------
     *         Sample Rejected
     *------------------------------------------*/
    void on_sample_rejected(
        dds::sub::DataReader<T>& reader,
        const dds::core::status::SampleRejectedStatus& status) override 
    {
        LOG(WARNING) << "[DDS WARNING] Sample rejected:"
                     << " topic=" << reader.topic_description().name()
                     << " total=" << status.total_count()
                     << " reason=" << SampleRejectedReasonToStr(status->last_reason());
    }

private:
    /*------------------------------------------
     *          安全执行回调（可加锁）
     *------------------------------------------*/
    void SafeCallback(const T& data)
    {
        try {
            if (use_lock_) {
                std::lock_guard<std::mutex> lk(cb_mutex_);
                callback_(data);
            } else {
                callback_(data);
            }
        } catch (const std::exception& e) {
            LOG(ERROR) << "[DDS ERROR] Exception inside callback: " << e.what();
        }
    }

    /*------------------------------------------
     *         Reader 状态节流打印
     *------------------------------------------*/
    void PrintReaderStatusIfNeeded(dds::sub::DataReader<T>& reader)
    {
        auto now = std::chrono::steady_clock::now();
        constexpr auto kInterval = std::chrono::seconds(5);

        if (now - last_status_log_time_ < kInterval)
            return;

        auto cache_status = reader->datareader_cache_status();
        auto protocol_status = reader->datareader_protocol_status();

        LOG(INFO) << "[DDS Status] topic=" << reader.topic_description().name()
                  << " cache: {"
                  << "received=" << cache_status.sample_count()
                  << ", dropped=" << cache_status.ownership_dropped_sample_count()
                  << "}, protocol: {"
                  << "received=" << protocol_status.received_sample_count()
                  << ", out_of_order=" << protocol_status.out_of_range_rejected_sample_count()
                  << "}";

        last_status_log_time_ = now;
    }

private:
    CALLBACK_FN callback_;
    bool use_lock_{false};
    std::mutex cb_mutex_;
    std::function<void(std::function<void()>)> async_executor_;

    std::chrono::steady_clock::time_point last_status_log_time_;

    /*------------------------------------------
     *      辅助函数：将枚举转换为字符串
     *------------------------------------------*/
    static const char* SampleLostReasonToStr(const rti::core::status::SampleLostState& s)
    {
        using R = rti::core::status::SampleLostState;
        if (s == R::lost_by_samples_limit()) return "SAMPLES_LIMIT";
        if (s == R::lost_by_samples_per_instance_limit()) return "SAMPLES_PER_INSTANCE_LIMIT";
        if (s == R::lost_by_decode_failure()) return "DECODE_FAILURE";
        if (s == R::lost_by_deserialization_failure()) return "DESERIALIZATION_FAILURE";
        if (s == R::lost_by_writer()) return "LOST_BY_WRITER";
        if (s == R::lost_by_instances_limit()) return "INSTANCES_LIMIT";
        if (s == R::lost_by_out_of_memory()) return "OUT_OF_MEMORY";
        return "UNKNOWN";
    }

    static const char* SampleRejectedReasonToStr(const dds::core::status::SampleRejectedState& s)
    {
        using R = dds::core::status::SampleRejectedState;
        if (s == R::rejected_by_samples_limit ()) return "rejected_by_samples_limit";
        if (s == R::rejected_by_instances_limit ()) return "rejected_by_instances_limit";
        if (s == R::rejected_by_samples_per_instance_limit ())return "rejected_by_samples_per_instance_limit";
        if (s == R::rejected_by_samples_per_remote_writer_limit ()) return "rejected_by_samples_per_remote_writer_limit";
        if (s == R::rejected_by_remote_writers_per_virtual_queue_limit ()) return "rejected_by_remote_writers_per_virtual_queue_limit";
        if (s == R::rejected_by_decode_failure ()) return "rejected_by_decode_failure";
        return "UNKNOWN";
    }
};

// ---------------------------
// 内部上传任务结构
// ---------------------------
struct LogUploadTask {
    long start_time_ms;
    long end_time_ms;
    std::string file_name;
    std::string path;
    std::string seq_no;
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

        LogUploadManager() : keepalive_ms_(200) {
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

        std::string vectorToASCIIString(const std::vector<char>& data) {
            std::string result;
            for (char c : data) {
                if (std::isprint(static_cast<unsigned char>(c))) { // 只保留可打印字符
                    result += c;
                }
            }
            return result;
        }
        std::string vectorToHexString(const std::vector<char>& data) {
            std::ostringstream oss;
            oss << std::hex << std::setfill('0');

            for (auto byte : data) {
                // 转换为 unsigned，避免 char 被解释为字符
                oss << std::setw(2) << static_cast<int>(static_cast<unsigned char>(byte));
            }
            return oss.str();
        }
        int process_log_upload_impl(const LogUploadTask& task) {
            LOG(INFO) << "[process_log_upload_impl] processing seqNo=" << task.seq_no;

            //std::this_thread::sleep_for(std::chrono::seconds(2));
            return 0;
        }
     int init(){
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

    ~LogUploadManager() { stop(); }

    void start() {
        std::lock_guard<std::mutex> lk(mutex_);
        if (started_) return;
        stop_flag_.store(false);
        worker_thread_ = std::thread(&LogUploadManager::worker_loop, this);
        // ---- 启动 keep-alive 线程 ----
        keepalive_thread_ = std::thread(&LogUploadManager::keepalive_loop, this);
        started_ = true;
    }

    void stop() {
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

    void enqueue(LogUploadTask task) {
        {
            std::lock_guard<std::mutex> lk(mutex_);
            queue_.push(std::move(task));
        }
        cv_.notify_one();
    }
    bool InitSuccess(){
        return bInitSuccess_;
    }
private:
    void worker_loop() {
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

    void keepalive_loop() {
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

    enum class RegionType : uint8_t {
        Domestic      = 0x00,  // 0
        MiddleEast    = 0x01,  // 1
        CentralAsia   = 0x02,  // 2
        ReservedRange = 0x03,  // 表示 0x03 .. 0x3F 这类保留值
        Invalid
    };


    RegionType ParseRegionFromVehicleConfig(const std::vector<char>& value) {
        // 必须先检查长度
        if (value.size() < 2) {
            LOG(ERROR) << "RegionType::Invalid  VehicleConfig length < 2, actual size = " << value.size();
            return RegionType::Invalid;
        }
        uint8_t byte2 = static_cast<uint8_t>(value[1]);
        // 取低 6 bit (b5~b0)
        uint8_t region_code = byte2 & 0x3F;

        switch (region_code) {
            case 0x00:
                LOG(INFO)<<"RegionType::Domestic";
                return RegionType::Domestic;
            case 0x01: 
                LOG(INFO)<<"RegionType::MiddleEast";
                return RegionType::MiddleEast;
            case 0x02:
                LOG(INFO)<<"RegionType::CentralAsia";
                return RegionType::CentralAsia;
            default:
                LOG(INFO)<<"RegionType::ReservedRange";
                return RegionType::ReservedRange;   // 0x03 ~ 0x3F
        }
    }


    enum class Env {
        P =1,
        PP=2,
        QA=3
    };
private:
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::queue<LogUploadTask> queue_;
    std::atomic<bool> stop_flag_{false};
    std::thread worker_thread_;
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
};

// ---------------------------
// 上传实现占位函数
// ---------------------------
static int process_log_upload_impl(const LogUploadTask& task) {
    LOG(INFO) << "[process_log_upload_impl] processing seqNo=" << task.seq_no;
    
    //std::this_thread::sleep_for(std::chrono::seconds(2));
    return 0;
}


class DDSSubscriberManager {
public:
    DDSSubscriberManager(const dds::core::StringSeq& config_file,
                         const std::string& participant_name)
        : config_file_(config_file),
          participant_name_(participant_name) {}

    // -----------------------
    // 设置 topic 回调
    // -----------------------
    void set_wifi_callback(
        std::function<void(const IDCU_ADCU::WIFI::WifiStateMsgs::WifiState&)> cb) {
        wifi_callback_ = std::move(cb);
    }

    void set_log_upload_callback(
        std::function<void(const IDCU_ADCU::LogUpload::LogUploadReqMsgs::LogUploadReq&)> cb) {
        log_upload_callback_ = std::move(cb);
    }

    ~DDSSubscriberManager() { shutdown(); }

    // -----------------------
    // 初始化 DDS
    // -----------------------
    int init() {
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
    void wait_for_shutdown() {
        std::unique_lock<std::mutex> lock(cv_mutex_);
        cv_.wait(lock, [this]() { return stop_flag_.load(); });
    }

    void shutdown() {
        stop_flag_.store(true);
        if (log_upload_manager_) {
            log_upload_manager_->stop();
        }
        cv_.notify_all();
    }

    void on_wifistate_msgs(const IDCU_ADCU::WIFI::WifiStateMsgs::WifiState& wifi_state){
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

    void on_loguploadreq_msgs(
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
private:
    // -----------------------
    // 查找 DataReader (XML 查找)
    // -----------------------
    template <typename T>
    std::optional<dds::sub::DataReader<T>>
    find_reader(const std::string& reader_name) {
        if (!participant_.has_value()) {
            LOG(ERROR) << "[DDS] find_reader: participant not initialized";
            return std::nullopt;
        }

        auto reader = rti::sub::find_datareader_by_name<
            dds::sub::DataReader<T>>(
            participant_.value(), reader_name);

        if (reader == dds::core::null) {
            LOG(ERROR) << "[DDS] Cannot find reader: " << reader_name;
            return std::nullopt;
        }

        return reader;
    }

    // -----------------------
    // 设置 Listener
    // -----------------------
    void setup_listeners() {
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

    int log_error(int code, const std::string & error_msg) {
        LOG(ERROR) << "[DDS] DDSSubscriberManager returning error : " << error_msg;
        return code;
    }

    std::string get_current_default_gateway() {
        std::string gateway;
        FILE* pipe = popen("ip route show default | awk '/default/ {print $3}'", "r");
        if (pipe) {
            char buffer[128];
            if (fgets(buffer, sizeof(buffer), pipe)) {
                gateway = buffer;
                if (!gateway.empty() && gateway.back() == '\n') gateway.pop_back();
            }
            pclose(pipe);
        }
        return gateway;
    }

private:
    dds::core::StringSeq config_file_;
    std::string participant_name_;
    std::optional<dds::core::QosProvider> default_provider_;
    std::optional<dds::domain::DomainParticipant> participant_;

    // optional DataReader
    std::optional<dds::sub::DataReader<
        IDCU_ADCU::WIFI::WifiStateMsgs::WifiState>> wifi_reader_;

    std::optional<dds::sub::DataReader<
        IDCU_ADCU::LogUpload::LogUploadReqMsgs::LogUploadReq>> log_upload_reader_;

    std::shared_ptr<
        ReaderListener<IDCU_ADCU::WIFI::WifiStateMsgs::WifiState,
                       std::function<void(const IDCU_ADCU::WIFI::WifiStateMsgs::WifiState&)>>>
        wifi_listener_;

    std::shared_ptr<
        ReaderListener<IDCU_ADCU::LogUpload::LogUploadReqMsgs::LogUploadReq,
                       std::function<void(const IDCU_ADCU::LogUpload::LogUploadReqMsgs::LogUploadReq&)>>>
        log_listener_;

    std::function<void(const IDCU_ADCU::WIFI::WifiStateMsgs::WifiState&)> wifi_callback_;
    std::function<void(const IDCU_ADCU::LogUpload::LogUploadReqMsgs::LogUploadReq&)> log_upload_callback_;

    std::condition_variable cv_;
    std::mutex cv_mutex_;
    std::atomic<bool> stop_flag_{false};
    // 类成员变量，替代原来的局部常量
    const std::string eth06_gateway_ = "172.16.6.16";
    const std::string default_gateway_ = "172.16.3.5";
    std::unique_ptr<LogUploadManager> log_upload_manager_;

};


// 全局 DDSSubscriberManager 指针，供 signal handler 使用
std::shared_ptr<DDSSubscriberManager> g_dds_manager = nullptr;

void signal_handler(int /*sig*/) {
    if (g_dds_manager) {
        g_dds_manager->shutdown();
    }
}

int main(int argc, char *argv[]) {

    py::scoped_interpreter guard{};  // Python 初始化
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
    signal(SIGINT, signal_handler);
    signal(SIGTERM, signal_handler);

    dds::core::StringSeq config_files = {std::string("/app/qcraft/external/rtidds_rox/log_upload_dds.xml")};
    g_dds_manager = std::make_shared<DDSSubscriberManager>(config_files,
                                                          "ADCU::ADCU_external_DomainParticipant");

    if (g_dds_manager->init() != 0) {
        LOG(ERROR) << "[MAIN] DDSSubscriberManager init failed";
        return -1;
    }
    LOG(INFO) << "g_dds_manager->init() success" ;

    // 阻塞直到收到 SIGINT 或 SIGTERM
    g_dds_manager->wait_for_shutdown();

    google::RemoveLogSink(&sink);
    google::ShutdownGoogleLogging();
}


