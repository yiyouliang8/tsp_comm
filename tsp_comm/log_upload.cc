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
#include <glog/logging.h>
#include <mutex>
#include <condition_variable>
#include <atomic>
#include <optional>
#include <csignal>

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
            if (!default_provider_) return log_error(-1);

            //------ 2) 注册用户类型 ------
            rti::domain::register_type<
                IDCU_ADCU::WIFI::WifiStateMsgs::WifiState>("WifiState_t");
            rti::domain::register_type<
                IDCU_ADCU::LogUpload::LogUploadReqMsgs::LogUploadReq>("LogUploadReq_t");

            //------ 3) 按 XML 配置创建 Participant ------
            //rti::domain::DomainParticipantConfigParams params(1);
            participant_ = default_provider_->extensions()
                               .create_participant_from_config(participant_name_);
            if (!participant_) return log_error(-2);

            //------ 4) 查找 DataReader（按名称） ------
            wifi_reader_ = find_reader<IDCU_ADCU::WIFI::WifiStateMsgs::WifiState>(
                "ADCU_Subscriber1::WifiStateReader");
            log_upload_reader_ =
                find_reader<IDCU_ADCU::LogUpload::LogUploadReqMsgs::LogUploadReq>(
                    "ADCU_Subscriber1::LogUploadReqReader");

            if (!wifi_reader_.has_value() || !log_upload_reader_.has_value())
                return log_error(-3);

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
        cv_.notify_all();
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
        if (wifi_callback_ && wifi_reader_.has_value()) {
            wifi_listener_ = std::make_shared<
                ReaderListener<IDCU_ADCU::WIFI::WifiStateMsgs::WifiState,
                               decltype(wifi_callback_)>>(
                wifi_callback_, true);

            wifi_reader_.value().set_listener(wifi_listener_, mask);
        }

        // LogUpload
        if (log_upload_callback_ && log_upload_reader_.has_value()) {
            log_listener_ = std::make_shared<
                ReaderListener<IDCU_ADCU::LogUpload::LogUploadReqMsgs::LogUploadReq,
                               decltype(log_upload_callback_)>>(
                log_upload_callback_, true);

            log_upload_reader_.value().set_listener(log_listener_, mask);
        }
    }

    int log_error(int code) {
        LOG(ERROR) << "[DDS] subscriberMain returning error code: " << code;
        return code;
    }
};


// 全局 DDSSubscriberManager 指针，供 signal handler 使用
std::shared_ptr<DDSSubscriberManager> g_dds_manager = nullptr;

void signal_handler(int /*sig*/) {
    if (g_dds_manager) {
        g_dds_manager->shutdown();
    }
}

int main(int argc, char *argv[]) {
    google::InitGoogleLogging("log_uploader");
    rti::config::Logger::instance().verbosity(rti::config::Verbosity::STATUS_ALL);
    rti::config::Logger::instance().print_format(rti::config::PrintFormat::VERBOSE_TIMESTAMPED);
    rti::config::Logger::instance().verbosity_by_category(rti::config::LogCategory::ALL_CATEGORIES);

    // 设置 signal handler
    signal(SIGINT, signal_handler);
    signal(SIGTERM, signal_handler);

    dds::core::StringSeq config_files = {std::string("/app/qcraft/external/rtidds_rox/log_upload_dds.xml")};
    g_dds_manager = std::make_shared<DDSSubscriberManager>(config_files,
                                                          "ADCU::ADCU_external_DomainParticipant");

    // 设置回调
    g_dds_manager->set_wifi_callback([](const IDCU_ADCU::WIFI::WifiStateMsgs::WifiState& wifiStatedata){
        //LOG(INFO) << "[MAIN] WifiState=" << data.IDCU_WifiCnctSts;
    });

    g_dds_manager->set_log_upload_callback([](const IDCU_ADCU::LogUpload::LogUploadReqMsgs::LogUploadReq& logUploadReqdata){
        //LOG(INFO) << "[MAIN] LogUploadReq=" << data.IDCU_TspLogUploadReq;
    });
    
    if (g_dds_manager->init() != 0) {
        LOG(ERROR) << "[MAIN] DDSSubscriberManager init failed";
        return -1;
    }

    // 阻塞直到收到 SIGINT 或 SIGTERM
    g_dds_manager->wait_for_shutdown();
}


