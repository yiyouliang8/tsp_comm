#include "ndds/ndds_cpp.h"
#include "MapConfig.h"
#include "MapConfigSupport.h"
#include <string>
#include <vector>
#include <iostream>

class MapConfigPublisher {
public:
    MapConfigPublisher() 
        : participant_(nullptr), publisher_(nullptr), topic_(nullptr), writer_(nullptr), typed_writer_(nullptr) {}
    ~MapConfigPublisher() { cleanup(); }

    // 初始化 DDS 并加载 QoS 配置文件
    bool init(const std::string& qos_profile_file = "USER_QOS_PROFILES.xml",
              const std::string& participant_profile = "MyParticipantLibrary::MyParticipant",
              const std::string& publisher_profile = "MyPublisher::MyPublisher",
              const std::string& topic_name = "MapConfigTopic",
              const std::string& writer_profile = "MyWriter::MyWriter") 
    {
        // 1. 创建 participant 并加载 XML 中的 Participant QoS
        participant_ = DDSTheParticipantFactory->create_participant_with_profile(
            0, participant_profile.c_str(), qos_profile_file.c_str(),
            nullptr, DDS_STATUS_MASK_NONE);
        if (!participant_) {
            std::cerr << "[DDS] create_participant_with_profile failed\n";
            return false;
        }

        // 2. 创建 publisher 并使用 XML 中的 Publisher QoS
        publisher_ = participant_->create_publisher_with_profile(
            publisher_profile.c_str(), qos_profile_file.c_str(),
            nullptr, DDS_STATUS_MASK_NONE);
        if (!publisher_) {
            std::cerr << "[DDS] create_publisher_with_profile failed\n";
            return false;
        }

        // 3. 创建 topic（Topic QoS 默认或 XML）
        topic_ = participant_->create_topic(
            topic_name.c_str(),
            "map_config::ConfigFileMsg",
            DDS_TOPIC_QOS_DEFAULT,
            nullptr,
            DDS_STATUS_MASK_NONE);
        if (!topic_) {
            std::cerr << "[DDS] create_topic failed\n";
            return false;
        }

        // 4. 创建 writer 并使用 XML 中的 DataWriter QoS
        writer_ = publisher_->create_datawriter_with_profile(
            topic_, writer_profile.c_str(), qos_profile_file.c_str(),
            nullptr, DDS_STATUS_MASK_NONE);
        if (!writer_) {
            std::cerr << "[DDS] create_datawriter_with_profile failed\n";
            return false;
        }

        typed_writer_ = map_config::ConfigFileMsgDataWriter::narrow(writer_);
        if (!typed_writer_) {
            std::cerr << "[DDS] narrow typed_writer failed\n";
            return false;
        }

        std::cout << "[DDS] Publisher initialized successfully with QoS file: " 
                  << qos_profile_file << "\n";
        return true;
    }

    void publish(int version, const std::vector<std::string>& files) {
        if (!typed_writer_) return;

        map_config::ConfigFileMsg msg;
        msg.data.version = version;
        msg.data.files.ensure_length(files.size(), files.size());
        for (DDS_Long i = 0; i < static_cast<DDS_Long>(files.size()); ++i) {
            msg.data.files[i] = DDS_String_dup(files[i].c_str());
        }

        typed_writer_->write(msg, DDS_HANDLE_NIL);
    }

    void cleanup() {
        if (participant_) {
            if (publisher_) {
                if (writer_) publisher_->delete_datawriter(writer_);
                participant_->delete_publisher(publisher_);
            }
            if (topic_) participant_->delete_topic(topic_);
            DDSTheParticipantFactory->delete_participant(participant_);
        }
        participant_ = nullptr;
        publisher_ = nullptr;
        topic_ = nullptr;
        writer_ = nullptr;
        typed_writer_ = nullptr;
    }

private:
    DDSDomainParticipant* participant_;
    DDSPublisher* publisher_;
    DDSTopic* topic_;
    DDSDataWriter* writer_;
    map_config::ConfigFileMsgDataWriter* typed_writer_;
};
