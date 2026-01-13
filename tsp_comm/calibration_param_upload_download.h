#pragma once
#include <string>
#include <cstdint>
#include <memory>
#include <pybind11/functional.h>
#include <pybind11/stl.h>
#include <pybind11/pybind11.h>
#include <pybind11/embed.h>
#include "libSysInfo/ISysInfoInterface.h"
#include "tbox_ctrl/TboxController.h"
#include "logging.h"
#include "calibration_param_upload_download_interface.h"
#include <iomanip>
#include <sstream>
#include <iostream>
namespace py = pybind11;
using namespace pybind11::literals;

namespace rox {
namespace tsp_comm {
class __attribute__((visibility("default"))) CalibrationParamUploadDownload :public ICalibrationParamUploadDownloadInterface {
public:
     CalibrationParamUploadDownload(){};

    // 实现接口方法
    int init() override;
    int calibrationParamUpload(
        const std::string& compressedFilePath,
        const std::string& md5) override;
    int calibrationParamDownload(
        const std::string& saveFilePath,
        std::string& outMd5) override;
    CalibrationQueryResult calibrationParamQuery() override;

     std::string vectorToASCIIString(const std::vector<char>& data);
     std::string vectorToHexString(const std::vector<char>& data);
     std::vector<uint8_t> hex_to_bytes(const std::string& hex_str);

    enum class RegionType : uint8_t {
        Domestic      = 0x00,  // 0
        MiddleEast    = 0x01,  // 1
        CentralAsia   = 0x02,  // 2
        ReservedRange = 0x03,  // 表示 0x03 .. 0x3F 这类保留值
        Invalid
    };
    enum class Env {
        P =1,
        PP=2,
        QA=3
    };
    RegionType ParseRegionFromVehicleConfig(const std::vector<char>& value);
    static std::once_flag python_init_flag_;
private:

    // 友元声明，允许接口的GetInstance创建实例
    friend std::shared_ptr<ICalibrationParamUploadDownloadInterface> 
        ICalibrationParamUploadDownloadInterface::GetInstance();

    bool bInitSuccess_ = false;
    std::shared_ptr<minieye::dolink::ISysInfoInterface> mInterface_=nullptr;
    std::string      vin_;
    std::string      sn_;
    std::string      env_;
    std::string      region_;
    std::vector<char> com_key_{128, '\0'};
    pybind11::object py_callibration_parameter_uploaddownload_class_     = py::none();
    pybind11::object py_callibration_parameter_uploaddownload_instance_  = py::none();

};

}
}