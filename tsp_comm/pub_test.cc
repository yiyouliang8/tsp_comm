#include <dds/dds.hpp>
//#include "dds/core/QosProvider.hpp"
#include "dds/core/ddscore.hpp"
#include "dds/sub/DataReader.hpp"
#include "dds/sub/find.hpp"
#include "dds/pub/DataWriter.hpp"
#include "dds/pub/find.hpp"
#include "rti/config/Logger.hpp"
#include "log_upload.hpp"
#include <thread>
#include <chrono>

int main() {
    try {
        // -----------------------
        // 1) 加载 XML 配置
        // -----------------------
        dds::core::StringSeq config_files = {"/app/qcraft/external/rtidds_rox/log_upload_dds.xml"};
        std::string participant_name = "IDCU::IDCU_external_DomainParticipant";

        rti::core::QosProviderParams provider_params;
        provider_params.url_profile(config_files);
        rti::core::default_qos_provider_params(provider_params);

        auto default_provider = dds::core::QosProvider::Default();

        //------ 2) 注册用户类型 ------
        rti::domain::register_type<
            IDCU_ADCU::WIFI::WifiStateMsgs::WifiState>("WifiState_t");
        rti::domain::register_type<
            IDCU_ADCU::LogUpload::LogUploadReqMsgs::LogUploadReq>("LogUploadReq_t");

        // -----------------------
        // 2) 创建 Participant
        // -----------------------
        auto participant = default_provider.extensions()
                                   .create_participant_from_config(participant_name);


        // -----------------------
        // 3) 查找 Publisher 和 DataWriter
        // -----------------------
        auto publisher = rti::pub::find_publisher(participant, "IDCU_Publisher1");


        auto writer = rti::pub::find_datawriter_by_name<
        dds::pub::DataWriter<IDCU_ADCU::LogUpload::LogUploadReqMsgs::LogUploadReq>>(
        publisher, "LogUploadReqWriter");
        
        std::cout << "Publisher ready, sending data..." << std::endl;
        while(1){
            // -----------------------
            // 4) 构造并发送数据
            // -----------------------
            IDCU_ADCU::LogUpload::LogUploadReqMsgs::LogUploadReq data;
            data.IDCU_TspLogUploadReq(R"({
                "startTime": 1700000000000,
                "endTime": 1700003600000,
                "fileName": "",
                "path": "",
                "seqNo": "t2p0K7cHdKx"
            })");

            writer.write(data);
            std::cout << "Data published!" << std::endl;

            // -----------------------
            // 5) 保持程序运行，确保 Subscriber 收到
            // -----------------------
            std::this_thread::sleep_for(std::chrono::seconds(1));
        }

    } catch (const std::exception &e) {
        std::cerr << "Exception: " << e.what() << std::endl;
        return -1;
    }

    return 0;
}