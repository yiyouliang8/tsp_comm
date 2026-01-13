#include "calibration_param_upload_download.h"
namespace rox {
namespace tsp_comm {

std::once_flag CalibrationParamUploadDownload::python_init_flag_;
static void EnsurePythonInitialized() {
    std::call_once(CalibrationParamUploadDownload::python_init_flag_, []() {
        if (!Py_IsInitialized()) {
            LOG(INFO) << "Initializing Python interpreter...";
            
            // 设置 Python 路径（如果需要）
            Py_Initialize();

            // 导入 sys 模块并添加路径
            py::module sys = py::module::import("sys");
            sys.attr("path").attr("append")("/app/qcraft/external/rox_tsp_comm_sdk");

            LOG(INFO) << "Python interpreter initialized successfully";
        }
    });
}

int CalibrationParamUploadDownload::init(){
    LOG(INFO) << "begin CalibrationParamUploadDownload Init() ";

    EnsurePythonInitialized();

    py::gil_scoped_acquire gil;

    const std::string app_name = "calibration_param_upload_download";
    const std::string log_dir = "/log/rox";

    auto sink = glog_python_logging::DailyRollingLogSink::InstancePtr(app_name, log_dir);

    // 绑定 Python logging 到 glog
    LOG(INFO) << "[LOG INIT] Glog initialized, log file: " << sink->CurrentLogFile();


    bInitSuccess_ = false;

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
    //com_key_ = vectorToHexString(value);
    com_key_ = value;

    memset(value.data(), 0, value.size());
    iRet = mInterface_->GetVehicleConfiguration(value);
    if (iRet != 0) { 
        LOG(ERROR) << "GetVehicleConfiguration failed\n"; 
        return -1; 
    }
    LOG(INFO)<<"mInterface_->GetVehicleConfiguration value = "<<vectorToHexString(value);

    RegionType sales_region = ParseRegionFromVehicleConfig(value);
    region_ = (sales_region == RegionType::Domestic) ? "domestic" :"foreign";

    LOG(INFO) << "vin_        = " << vin_ << "\n"
              << "sn_         = " << sn_ << "\n"
              //<< "com_key_    = " << com_key_ << "\n"
              << "env_        = " << env_ << "\n"
              << "region_     = " << region_;


    try {
        //py::gil_scoped_acquire gil;

        // 1?设置 Python 模块路径
        py::module sys = py::module::import("sys");
        py::print(sys.attr("path"));
        // 2?导入 Nuitka 编译生成的 .so 模块
        // 注意 import 时只用模块名，不带 .so 后缀
        py::module callibration_parameter_impl_module = py::module::import("tsp_client_callibration_api");

        // 3?获取 Python 类
        py_callibration_parameter_uploaddownload_class_ = callibration_parameter_impl_module.attr("APIClient");
    } catch (const py::error_already_set &e) {
        LOG(ERROR) << "[C++] Python import/init error: " << e.what();
        py_callibration_parameter_uploaddownload_class_ = py::none();
    } catch (...) {
        LOG(ERROR) << "[C++] Unknown error when importing Python module\n";
        py_callibration_parameter_uploaddownload_class_ = py::none();
    }

    py_callibration_parameter_uploaddownload_instance_ = py::none();
    if (py_callibration_parameter_uploaddownload_class_.is_none()) {
        LOG(ERROR) << "[C++] py_log_uploader_impl_class_ invalid — call .\n";
        return -1;
    }
    // 创建 Python 类实例
    try {
        //py::gil_scoped_acquire gil;
        // 使用位置参数实例化 Python 类
        py::bytes py_key = py::bytes(
            reinterpret_cast<const char*>(com_key_.data()),
            com_key_.size()
        );
        py_callibration_parameter_uploaddownload_instance_ = py_callibration_parameter_uploaddownload_class_(
            "vin"_a = vin_,
            "sn"_a = sn_,
            "env"_a = env_,
            "key"_a = py_key,
            "region"_a = region_,
            "debug_mode"_a = false
        );

        LOG(INFO) << "[C++] CalibrationParamUploadDownload init success  ";
    } catch (const py::error_already_set& e) {
        LOG(ERROR) << "[C++] Python failed: " << e.what();
        return -1;
    }

    bInitSuccess_ = true;
    LOG(INFO) << "CalibrationParamUploadDownload Init() Success";
    return 0;
}

std::vector<uint8_t> CalibrationParamUploadDownload::hex_to_bytes(const std::string& hex_str){
    std::vector<uint8_t> bytes;
    
    if (hex_str.length() % 2 != 0) {
        throw std::runtime_error("Hex string must have even length");
    }
    
    for (size_t i = 0; i < hex_str.length(); i += 2) {
        std::string byte_str = hex_str.substr(i, 2);
        unsigned int byte;
        std::stringstream ss;
        ss << std::hex << byte_str;
        ss >> byte;
        bytes.push_back(static_cast<uint8_t>(byte));
    }

    return bytes;
}


int CalibrationParamUploadDownload::calibrationParamUpload(
    const std::string& compressedFilePath,
    const std::string& md5)  {
    
    py::gil_scoped_acquire gil;
    
    // 1. 提前检查Python实例是否有效
    if (py_callibration_parameter_uploaddownload_instance_.is_none()) {
        LOG(ERROR) << "[C++] py_callibration_parameter_uploaddownload_instance_ invalid (none)";
        return -1;
    }
    int upload_result = -1;
    try {
        // 2. 直接调用Python函数并转换结果
        py::object result = py_callibration_parameter_uploaddownload_instance_.attr("upload")(
            compressedFilePath,
            md5
        );

        // 3. 处理返回值，添加更多错误检查
        if (result.is_none()) {
            LOG(ERROR) << "[C++] calibrationParamUpload Python upload function returned None";
            return -1;
        }

        upload_result = result.cast<int>();
        LOG(INFO) << "[C++] calibrationParamUpload upload return value: " << upload_result;
        return upload_result;
    } catch (const py::error_already_set &e_call) {
        // 捕获 Python 调用抛出的异常，打印详细 traceback
        LOG(ERROR) << "[C++] Python exception during calibrationParamUpload: " << e_call.what();
        try {
            py::object tb = py::module::import("traceback").attr("format_exc")();
            std::string tb_str = std::string(py::str(tb));
            LOG(ERROR) << "[C++] Python traceback:\n" << tb_str;
        } catch (const std::exception &ex) {
            LOG(ERROR) << "[C++] Failed to fetch Python traceback: " << ex.what();
        }
        return -1;
    }
    return upload_result;
}

int CalibrationParamUploadDownload::calibrationParamDownload(
    const std::string& saveFilePath,
    std::string& outMd5)  {
    py::gil_scoped_acquire gil;
    if (py_callibration_parameter_uploaddownload_instance_.is_none()) {
        LOG(ERROR) << "[C++] py_callibration_parameter_uploaddownload_instance_ invalid (none)";
        return -1;
    }

    int download_result = -1;  // 默认值
    std::string md5_value;     // 存储md5值

    try {
        py::object result = py_callibration_parameter_uploaddownload_instance_.attr("download")(saveFilePath);

        // 检查返回值是否是tuple
        if (py::isinstance<py::tuple>(result)) {
            py::tuple result_tuple = result.cast<py::tuple>();

            if (result_tuple.size() >= 2) {
                // 获取第一个值（int）
                download_result = result_tuple[0].cast<int>();

                // 获取第二个值（str）作为md5
                std::string py_md5 = result_tuple[1].cast<std::string>();

                // 将md5赋值给输出参数
                outMd5 = py_md5;

                LOG(INFO) << "[C++] calibrationParamDownload download return value: " 
                         << download_result << ", md5: " << outMd5;
            }
        }
    } catch (const py::error_already_set &e_call) {
        // 捕获 Python 调用抛出的异常，打印详细 traceback
        LOG(ERROR) << "[C++] Python exception during calibrationParamDownload: " << e_call.what();
        try {
            py::object tb = py::module::import("traceback").attr("format_exc")();
            std::string tb_str = std::string(py::str(tb));
            LOG(ERROR) << "[C++] Python traceback:\n" << tb_str;
        } catch (const std::exception &ex) {
            LOG(ERROR) << "[C++] Failed to fetch Python traceback: " << ex.what();
        }
        return -1;
    }

    return download_result;
}

ICalibrationParamUploadDownloadInterface::CalibrationQueryResult CalibrationParamUploadDownload::calibrationParamQuery() {
    py::gil_scoped_acquire gil;
    if (py_callibration_parameter_uploaddownload_instance_.is_none()) {
        LOG(ERROR) << "[C++] py_callibration_parameter_uploaddownload_instance_ invalid (none)";
        return ICalibrationParamUploadDownloadInterface::CalibrationQueryResult::Failed;
    }

    if (py_callibration_parameter_uploaddownload_instance_.is_none()) {
        LOG(ERROR) << "[C++] py_callibration_parameter_uploaddownload_instance_ invalid (none)";
        return ICalibrationParamUploadDownloadInterface::CalibrationQueryResult::Failed;
    }
    int query_result = -1;  // 默认值
    py::object result = py::none();
    try {
        result = py_callibration_parameter_uploaddownload_instance_.attr("query")();
        // 将 Python 返回值转换为 C++ int
        if (!result.is_none()) {
            query_result = result.cast<int>();
            LOG(INFO) << "[C++] calibrationParamQuery calibrationParamQuery return value: " << query_result;
            return static_cast<ICalibrationParamUploadDownloadInterface::CalibrationQueryResult>(query_result);
        }
        else{
            LOG(ERROR) << "[C++] result.is_none  ";
            return ICalibrationParamUploadDownloadInterface::CalibrationQueryResult::Failed;
        }
    } catch (const py::error_already_set &e_call) {
        // 捕获 Python 调用抛出的异常，打印详细 traceback
        LOG(ERROR) << "[C++] Python exception during query: " << e_call.what();
        try {
            py::object tb = py::module::import("traceback").attr("format_exc")();
            std::string tb_str = std::string(py::str(tb));
            LOG(ERROR) << "[C++] Python traceback:\n" << tb_str;
        } catch (const std::exception &ex) {
            LOG(ERROR) << "[C++] Failed to fetch Python traceback: " << ex.what();
        }
        return ICalibrationParamUploadDownloadInterface::CalibrationQueryResult::Failed;
    }
}

CalibrationParamUploadDownload::RegionType CalibrationParamUploadDownload::ParseRegionFromVehicleConfig(const std::vector<char>& value) {
    // 必须先检查长度
    if (value.size() < 2) {
        LOG(ERROR) << "RegionType::Invalid  VehicleConfig length < 2, actual size = " << value.size();
        return CalibrationParamUploadDownload::RegionType::Invalid;
    }
    uint8_t byte2 = static_cast<uint8_t>(value[1]);
    // 取低 6 bit (b5~b0)
    uint8_t region_code = byte2 & 0x3F;

    switch (region_code) {
        case 0x00:
            LOG(INFO)<<"RegionType::Domestic";
            return CalibrationParamUploadDownload::RegionType::Domestic;
        case 0x01: 
            LOG(INFO)<<"RegionType::MiddleEast";
            return RegionType::MiddleEast;
        case 0x02:
            LOG(INFO)<<"RegionType::CentralAsia";
            return CalibrationParamUploadDownload::RegionType::CentralAsia;
        default:
            LOG(INFO)<<"RegionType::ReservedRange";
            return CalibrationParamUploadDownload::RegionType::ReservedRange;   // 0x03 ~ 0x3F
    }
}

std::string CalibrationParamUploadDownload::vectorToASCIIString(const std::vector<char>& data) {
    std::string result;
    for (char c : data) {
        if (std::isprint(static_cast<unsigned char>(c))) { // 只保留可打印字符
            result += c;
        }
    }
    return result;
}

std::string CalibrationParamUploadDownload::vectorToHexString(const std::vector<char>& data) {
    std::ostringstream oss;
    oss << std::hex << std::setfill('0');

    for (auto byte : data) {
        // 转换为 unsigned，避免 char 被解释为字符
        oss << std::setw(2) << static_cast<int>(static_cast<unsigned char>(byte));
    }
    return oss.str();
}

}
}