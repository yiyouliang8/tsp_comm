#pragma once

#include <string>
#include <vector>
#include <utility>
#include <iostream>
#include <iomanip> 
#include <pybind11/embed.h>
#include "libSysInfo/ISysInfoInterface.h"
namespace py = pybind11;
/**
 * @brief C++ 封装 Python 类 MapConfigFileDownloader 的包装器
 * 允许通过 Pybind11 在 C++ 中直接调用 Python 脚本逻辑。
 */
class __attribute__((visibility("default"))) MapConfigFileDownloaderWrapper {
public:
    enum class Env {
		P =1,
        PP=2,
        QA=3
    };
    /**
     * @brief 构造函数
     * @param vin      车辆 VIN
     * @param sn       设备序列号
     * @param com_key  通信密钥
     */
    MapConfigFileDownloaderWrapper();

    /**
     * @brief 启动下载器（调用 Python 端 start()）
     */
    void start();
	
    int Init();

    /**
     * @brief 调用 Python 端 _download_config_files()
     * @param ts 时间戳
     * @return pair<status_code, vector<下载到的文件路径>>
     */
    std::pair<int, std::vector<std::string>> download_config_files(double ts);

    /**
     * @brief 析构函数
     */
    ~MapConfigFileDownloaderWrapper();

private:
    pybind11::object py_downloader_class_;
    pybind11::object downloader_instance_;
	std::string      vin_;
	std::string      sn_;
	std::string      env_;
	std::string      com_key_{128, '\0'};
	std::shared_ptr<minieye::dolink::ISysInfoInterface> mInterface=nullptr;
    std::string VectorCharToString(const std::vector<char>& buf) {
        return std::string(buf.data(), strnlen(buf.data(), buf.size()));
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
};
