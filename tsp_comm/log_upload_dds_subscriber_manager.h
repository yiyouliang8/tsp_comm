#pragma once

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
#include "log_upload_manager.h"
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
        : callback_(std::move(cb)), use_lock_(thread_safe),async_executor_(nullptr)
    {
        //last_status_log_time_ = std::chrono::steady_clock::now();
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
            // ---- 1) 快速 take 样本 ----
            dds::sub::LoanedSamples<T> samples = reader.take();

            // ---- 2) 将有效样本拷贝到独立 vector ----
            //      避免 sample.data() 在 LoanedSamples 生命周期结束后失效
            std::vector<T> local_copies;
            local_copies.reserve(samples.length());

            for (const auto& sample : samples) {
                if (!sample.info().valid()) continue;
                local_copies.push_back(sample.data());  // 拷贝数据（最安全）
            }

            // ---- 3) 异步处理 ----
            if (async_executor_) {
                auto self = this->shared_from_this();

                // 必须 move local_copies，否则会被销毁
                async_executor_([self, data_vec = std::move(local_copies)]() mutable {
                    for (auto& d : data_vec) {
                        self->SafeCallback(d);
                    }
                });
            }
            else {
                // ---- 4) 同步处理（仍然用本地副本） ----
                for (const auto& d : local_copies) {
                    SafeCallback(d);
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
                // 只在锁内做最小工作：拷贝 callback 对象（轻量）
                std::function<void(const T&)> cb_copy;
                {
                    std::lock_guard<std::mutex> lk(cb_mutex_);
                    cb_copy = callback_;
                }
                // 在不持锁的情况下调用用户回调
                if (cb_copy) cb_copy(data);
            } else {
                callback_(data);
            }
        } catch (const std::exception& e) {
            LOG(ERROR) << "[DDS ERROR] Exception inside callback: " << e.what();
        } catch (...) {
            LOG(ERROR) << "[DDS ERROR] Unknown exception inside callback";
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
    std::function<void(std::function<void()>)> async_executor_ = nullptr;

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
        std::function<void(const IDCU_ADCU::WIFI::WifiStateMsgs::WifiState&)> cb);

    void set_log_upload_callback(
        std::function<void(const IDCU_ADCU::LogUpload::LogUploadReqMsgs::LogUploadReq&)> cb);


    ~DDSSubscriberManager() { 
        stop(); 
    }

    // -----------------------
    // 初始化 DDS
    // -----------------------
    int init();

    void stop();

    void on_wifistate_msgs(const IDCU_ADCU::WIFI::WifiStateMsgs::WifiState& wifi_state);

    void start_log_upload();

    void on_loguploadreq_msgs(
        const IDCU_ADCU::LogUpload::LogUploadReqMsgs::LogUploadReq& log_upload_req);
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
    void setup_listeners();

    int log_error(int code, const std::string & error_msg) {
        LOG(ERROR) << "[DDS] DDSSubscriberManager returning error : " << error_msg;
        return code;
    }

    std::string get_current_default_gateway() 
    {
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

    // 类成员变量，替代原来的局部常量
    const std::string eth06_gateway_   = "172.16.6.16";
    const std::string default_gateway_ = "172.16.3.5";
    std::unique_ptr<LogUploadManager> log_upload_manager_;

};