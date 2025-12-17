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
    : public dds::sub::NoOpDataReaderListener<T>
{
public:
    explicit ReaderListener(CALLBACK_FN cb)
        : callback_(std::move(cb))
    {
        //last_status_log_time_ = std::chrono::steady_clock::now();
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

            for (const auto& sample : samples) {
                if (!sample.info().valid()) continue;
                callback_(sample.data());  // 拷贝数据（最安全）
            }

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
    CALLBACK_FN callback_;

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


template<typename T>
class RingBufferQueue {
public:
    explicit RingBufferQueue(size_t capacity)
        : buffer_(capacity), capacity_(capacity), head_(0), tail_(0), size_(0), closed_(false) {}

    // 推入数据，如果满了覆盖最老的数据
    void push(T item) {
        std::lock_guard<std::mutex> lk(mutex_);
        if (closed_) return;

        buffer_[tail_] = std::move(item);
        tail_ = (tail_ + 1) % capacity_;

        if (size_ < capacity_) {
            ++size_;
        } else {
            // 队列满，覆盖最老的数据
            head_ = (head_ + 1) % capacity_;
        }

        cv_.notify_one();
    }

    // 非阻塞弹出最老的数据
    std::optional<T> try_pop() {
        std::lock_guard<std::mutex> lk(mutex_);
        if (size_ == 0) return {};
        T item = std::move(buffer_[head_]);
        head_ = (head_ + 1) % capacity_;
        --size_;
        return item;
    }

    // 阻塞弹出最老的数据，如果队列关闭且为空返回空 optional
    std::optional<T> wait_pop() {
        std::unique_lock<std::mutex> lk(mutex_);
        cv_.wait(lk, [this]{ return closed_ || size_ > 0; });

        if (size_ == 0) return {}; // 队列关闭且为空

        T item = std::move(buffer_[head_]);
        head_ = (head_ + 1) % capacity_;
        --size_;
        return item;
    }

    void close() {
        std::lock_guard<std::mutex> lk(mutex_);
        closed_ = true;
        cv_.notify_all();
    }

    bool empty() const {
        std::lock_guard<std::mutex> lk(mutex_);
        return size_ == 0;
    }

    bool closed() const {
        std::lock_guard<std::mutex> lk(mutex_);
        return closed_;
    }

    size_t size() const {
        std::lock_guard<std::mutex> lk(mutex_);
        return size_;
    }

    size_t capacity() const { return capacity_; }

private:
    std::vector<T> buffer_;
    size_t capacity_;
    size_t head_;
    size_t tail_;
    size_t size_;
    bool closed_;

    mutable std::mutex mutex_;
    std::condition_variable cv_;
};


class DDSSubscriberManager {
public:
    DDSSubscriberManager(const dds::core::StringSeq& config_file,
                         const std::string& participant_name)
        : config_file_(config_file),
          participant_name_(participant_name),wifi_queue_(100), logupload_queue_(50) {}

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

    void process_wifi_queue();

    void process_logupload_queue();

    void start_processing_threads();    

    void stop_processing_threads();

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

    void set_wifi_avaliable(bool wifi_avaliable);
    bool get_wifi_avaliable();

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

    // 队列
    RingBufferQueue<IDCU_ADCU::WIFI::WifiStateMsgs::WifiState> wifi_queue_;
    RingBufferQueue<IDCU_ADCU::LogUpload::LogUploadReqMsgs::LogUploadReq> logupload_queue_;

    bool wifi_avaliable_ = false;

    // 现有回调，改成从队列取
    void on_wifistate_msgs_queue(const IDCU_ADCU::WIFI::WifiStateMsgs::WifiState& data);
    void on_loguploadreq_msgs_queue(const IDCU_ADCU::LogUpload::LogUploadReqMsgs::LogUploadReq& data);
    std::atomic<bool> stop_flag_{false};
    std::thread wifi_thread_;
    std::thread logupload_thread_;
    // 类成员变量，替代原来的局部常量
    std::unique_ptr<LogUploadManager> log_upload_manager_;

};