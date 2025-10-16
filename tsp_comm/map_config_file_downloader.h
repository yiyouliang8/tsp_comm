#pragma once

#include <string>
#include <vector>
#include <utility>
#include <iostream>
#include <pybind11/embed.h>

/**
 * @brief C++ 封装 Python 类 MapConfigFileDownloader 的包装器
 * 允许通过 Pybind11 在 C++ 中直接调用 Python 脚本逻辑。
 */
class MapConfigFileDownloaderWrapper {
public:
    /**
     * @brief 构造函数
     * @param vin      车辆 VIN
     * @param sn       设备序列号
     * @param com_key  通信密钥
     */
    MapConfigFileDownloaderWrapper(const std::string &vin,
                                   const std::string &sn,
                                   const std::string &com_key);

    /**
     * @brief 启动下载器（调用 Python 端 start()）
     */
    void start();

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
    pybind11::object py_downloader_class;
    pybind11::object downloader_instance;
};
