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
#include <getopt.h>

void print_usage(const char* prog) {
    //海外QA测试："seqNo": "rJPOrc0WMGA"
    //国内QA测试："seqNo": "t2p0K7cHdKx"
    std::cout << "\n用法:\n"
              << "  " << prog << " --start <ms> --end <ms> --seq <string> --wifi <0|1> [--config <path>]\n\n"
              << "参数:\n"
              << "  --start    日志开始时间戳(ms)\n"
              << "  --end      日志结束时间戳(ms)\n"
              << "  --seq      seqNo 字符串\n"
              << "  --wifi     Wifi 状态: 0=Init_No_Wifi, 1=VDC_Wifi_Connected\n"
              << "  --config   XML配置文件路径 (可选，默认: /app/qcraft/external/rox_tsp_comm_sdk/log_upload_dds.xml)\n\n"
              << "示例:\n"
              << "  " << prog << " --start 1764560017708 --end 1764647055191 "
              << "--seq rJPOrc0WMGA --wifi 1\n"
              << "  " << prog << " --start 1764560017708 --end 1764647055191 "
              << "--seq rJPOrc0WMGA --wifi 1 --config /path/to/custom_config.xml\n"
              << "  " << prog << " -s 1764560017708 -e 1764647055191 -q rJPOrc0WMGA -w 1 -c ./my_dds_config.xml\n\n";
}

int main(int argc, char* argv[]) {
    // ===============================
    // 解析命令行参数
    // ===============================
    long long startTime = 1764560017708;
    long long endTime   = 1764647055191;
    std::string seqNo   = "rJPOrc0WMGA";
    int wifiState       = 0; // 默认 Init_No_Wifi
    std::string configFile = "/app/qcraft/external/rox_tsp_comm_sdk/log_upload_dds.xml"; // 默认配置文件

    const struct option long_options[] = {
        {"start",  required_argument, 0, 's'},
        {"end",    required_argument, 0, 'e'},
        {"seq",    required_argument, 0, 'q'},
        {"wifi",   required_argument, 0, 'w'},
        {"config", required_argument, 0, 'c'},  // 新增的配置参数
        {"help",   no_argument,       0, 'h'},
        {0, 0, 0, 0}
    };

    int opt, idx;
    // 注意：短选项字符串中添加了 'c:'
    while ((opt = getopt_long(argc, argv, "s:e:q:w:c:h", long_options, &idx)) != -1) {
        switch (opt) {
            case 's': startTime = atoll(optarg); break;
            case 'e': endTime   = atoll(optarg); break;
            case 'q': seqNo     = optarg; break;
            case 'w': wifiState = atoi(optarg); break;
            case 'c': configFile = optarg; break;  // 处理配置文件参数
            case 'h':
            default:
                print_usage(argv[0]);
                return 0;
        }
    }

    std::cout << "\n======= 参数配置 =======" << std::endl;
    std::cout << "startTime = " << startTime << std::endl;
    std::cout << "endTime   = " << endTime   << std::endl;
    std::cout << "seqNo     = " << seqNo     << std::endl;
    std::cout << "wifiState = " << wifiState << std::endl;
    std::cout << "configFile = " << configFile << std::endl;  // 显示配置文件路径
    std::cout << "========================\n" << std::endl;

    // 验证配置文件是否存在（可选）
    // #include <fstream>
    // std::ifstream f(configFile.c_str());
    // if (!f.good()) {
    //     std::cerr << "错误: 配置文件不存在: " << configFile << std::endl;
    //     return -1;
    // }

    try {
        // -----------------------
        // 1) 加载 XML 配置
        // -----------------------
        dds::core::StringSeq config_files = {configFile};  // 使用命令行传入的配置文件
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
        // 3) 创建 Participant
        // -----------------------
        auto participant = default_provider.extensions()
                                   .create_participant_from_config(participant_name);

        // -----------------------
        // 4) 查找 Publisher 和 DataWriter
        // -----------------------
        auto publisher = rti::pub::find_publisher(participant, "IDCU_Publisher1");

        auto log_upload_writer =
            rti::pub::find_datawriter_by_name<
                dds::pub::DataWriter<IDCU_ADCU::LogUpload::LogUploadReqMsgs::LogUploadReq>
            >(publisher, "LogUploadReqWriter");

        auto wifi_status_writer =
            rti::pub::find_datawriter_by_name<
                dds::pub::DataWriter<IDCU_ADCU::WIFI::WifiStateMsgs::WifiState>
            >(publisher, "WifiStateWriter");

        // ================================
        // 循环发送
        // ================================
        while (true) {

            // ---- 构造日志上传请求 ----
            IDCU_ADCU::LogUpload::LogUploadReqMsgs::LogUploadReq log_req_data;

            std::string json = "{"
                "\"startTime\": " + std::to_string(startTime) + ","
                "\"endTime\":   " + std::to_string(endTime)   + ","
                "\"fileName\": \"\","
                "\"path\": \"\","
                "\"seqNo\": \"" + seqNo + "\""
                "}";

            log_req_data.IDCU_TspLogUploadReq(json);

            log_upload_writer.write(log_req_data);
            std::cout << "[SEND] LogUploadReq sent!" << std::endl;

            // ---- 构造 Wifi 状态 ----
            IDCU_ADCU::WIFI::WifiStateMsgs::WifiState wifistat_data;
            if (wifiState == 1) {
                wifistat_data.IDCU_WifiCnctSts(
                    IDCU_ADCU::WIFI::WifiStateMsgs::IDCU_WifiCnctSts::VDC_Wifi_Connected);
            } else {
                wifistat_data.IDCU_WifiCnctSts(
                    IDCU_ADCU::WIFI::WifiStateMsgs::IDCU_WifiCnctSts::Init_No_Wifi);
            }

            wifi_status_writer.write(wifistat_data);
            std::cout << "[SEND] WifiState sent!" << std::endl;

            std::this_thread::sleep_for(std::chrono::seconds(1));
        }

    } catch (const std::exception& e) {
        std::cerr << "Exception: " << e.what() << std::endl;
        return -1;
    }

    return 0;
}