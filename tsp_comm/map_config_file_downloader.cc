#include "map_config_file_downloader.h"
namespace py = pybind11;

MapConfigFileDownloaderWrapper::MapConfigFileDownloaderWrapper()
{
    try {
        py::gil_scoped_acquire gil;

        // 1️设置 Python 模块路径
        py::module sys = py::module::import("sys");
        py::print(sys.attr("path"));
        // 2️导入 Nuitka 编译生成的 .so 模块
        // 注意 import 时只用模块名，不带 .so 后缀
        py::module downloader_module = py::module::import("map_config_file_downloader");

        // 3️获取 Python 类
        py_downloader_class_ = downloader_module.attr("MapConfigFileDownloader");
    } catch (const py::error_already_set &e) {
        LOG(ERROR) << "[C++] Python import/init error: " << e.what();
        py_downloader_class_ = py::none();
    } catch (...) {
        LOG(ERROR) << "[C++] Unknown error when importing Python module\n";
        py_downloader_class_ = py::none();
    }
}


int MapConfigFileDownloaderWrapper::Init() {
    bInitSuccess_ = false;
    mInterface = minieye::dolink::ISysInfoInterface::GetInstance();
    if (!mInterface) {
        LOG(ERROR) << "ISysInfoInterface::GetInstance() failed";
        return -1;
    }
    if (mInterface->Init() != 0) {
        LOG(ERROR) << "init failed";
        return -1;
    }
    downloader_instance_ = py::none();  
    std::vector<char> value(128);
    int iRet = mInterface->GetSN(value);
    if (iRet != 0) {
        LOG(ERROR) << "GetSN failed\n"; 
        return -1; 
    }
    sn_ = vectorToASCIIString(value);
    
    memset(value.data(), 0, value.size());
    iRet = mInterface->GetVIN(value);
    if (iRet != 0) { 
        LOG(ERROR) << "GetVIN failed\n"; 
        return -1; 
    }
    vin_ = vectorToASCIIString(value);
    
    uint8_t type = 3;
    iRet = mInterface->GetEnvInfo(type);
    if (iRet != 0) { 
        LOG(ERROR) << "GetEnvInfo failed\n"; 
        return -1; 
    }
    LOG(INFO)<<"env type="<<static_cast<int>(type);
    env_ = (type == static_cast<uint8_t>(Env::P)) ? "p" :
           (type == static_cast<uint8_t>(Env::PP)) ? "pp" : "qa";

    uint64_t valid_utc = 0;
    memset(value.data(), 0, value.size());
    iRet = mInterface->GetCommunicationToken(value, valid_utc);
    if (iRet != 0) { 
        LOG(ERROR) << "GetCommunicationToken failed\n"; 
        return -1; 
    }

    //valid_utc 过期判断
    com_key_ = vectorToHexString(value);

    memset(value.data(), 0, value.size());
    iRet = mInterface->GetVehicleConfiguration(value);
    if (iRet != 0) { 
        LOG(ERROR) << "GetVehicleConfiguration failed\n"; 
        return -1; 
    }
    LOG(INFO)<<"mInterface->GetVehicleConfiguration value = "<<vectorToHexString(value);

    RegionType sales_region = ParseRegionFromVehicleConfig(value);
    region_ = (sales_region == RegionType::Domestic) ? "domestic" :"foreign";

    LOG(INFO) << "vin_        = " << vin_ << "\n"
              << "sn_         = " << sn_ << "\n"
              //<< "com_key_    = " << com_key_ << "\n"
              << "env_        = " << env_ << "\n"
              << "region_     = " << region_;


    if (py_downloader_class_.is_none()) {
        LOG(ERROR) << "[C++] py_downloader_class_ invalid — call .\n";
        return -1;
    }
    // 创建 Python 类实例
    try {
        py::gil_scoped_acquire gil;
        // 使用位置参数实例化 Python 类
        downloader_instance_ = py_downloader_class_(vin_, sn_, com_key_, env_, region_);
        LOG(INFO) << "[C++] Downloader py_downloader_class_ create successfull";
    } catch (const py::error_already_set& e) {
        LOG(ERROR) << "[C++] Python py_downloader_class_ create  failed: " << e.what();
        return -1;
    }
    bInitSuccess_ = true;
    LOG(INFO) << "MapConfigFileDownloaderWrapper Init() Success";
    return 0;
}

MapConfigFileDownloaderWrapper::RegionType MapConfigFileDownloaderWrapper::ParseRegionFromVehicleConfig(const std::vector<char>& value) {
    // 必须先检查长度
    if (value.size() < 2) {
        LOG(ERROR) << "RegionType::Invalid  VehicleConfig length < 2, actual size = " << value.size();
        return MapConfigFileDownloaderWrapper::RegionType::Invalid;
    }
    uint8_t byte2 = static_cast<uint8_t>(value[1]);
    // 取低 6 bit (b5~b0)
    uint8_t region_code = byte2 & 0x3F;

    switch (region_code) {
        case 0x00:
            LOG(INFO)<<"RegionType::Domestic";
            return MapConfigFileDownloaderWrapper::RegionType::Domestic;
        case 0x01: 
            LOG(INFO)<<"RegionType::MiddleEast";
            return RegionType::MiddleEast;
        case 0x02:
            LOG(INFO)<<"RegionType::CentralAsia";
            return MapConfigFileDownloaderWrapper::RegionType::CentralAsia;
        default:
            LOG(INFO)<<"RegionType::ReservedRange";
            return MapConfigFileDownloaderWrapper::RegionType::ReservedRange;   // 0x03 ~ 0x3F
    }
}


void MapConfigFileDownloaderWrapper::start() {
    py::gil_scoped_acquire gil;
    if (downloader_instance_.is_none()) {
        LOG(ERROR) << "[C++] Downloader instance invalid" ;
        return;
    }

    try {
         py::object result = downloader_instance_.attr("start")();
    } catch (const py::error_already_set& e) {
        LOG(ERROR) << "[C++] 调用 start() 失败: " << e.what();
    }
}


std::pair<int, std::vector<std::string>>
MapConfigFileDownloaderWrapper::download_config_files(double ts) {
    if (downloader_instance_.is_none()) {
        LOG(ERROR) << "[C++] Downloader instance invalid — call Init() and check return value before usage.\n";
        return {-1, {}};
    }
    try {
        // 调用 Python 函数
        py::object result = downloader_instance_.attr("_download_config_files")(ts);

        // 检查 Python 是否返回 None
        if (result.is_none()) {
            LOG(ERROR) << "[C++] Python 返回 None，可能下载失败或无可用配置文件。" << std::endl;
            return {-1, {}};
        }

        int version = -1;
        std::vector<std::string> files;

        // 如果返回的是 dict
        if (py::isinstance<py::dict>(result)) {
            py::dict res_dict = result.cast<py::dict>();

            // version
            if (res_dict.contains("version")) {
                try {
                    version = py::int_(res_dict["version"]);
                    LOG(ERROR) << "version=" << version << std::endl;
                } catch (const py::cast_error &e) {
                    LOG(ERROR) << "[C++] Python version 转换失败: " << e.what() << std::endl;
                }
            } else {
                LOG(ERROR) << "[C++] Python 字典中缺少 'version' 键。" << std::endl;
            }

            // files
            if (res_dict.contains("files")) {
                py::object py_files_obj = res_dict["files"];
                if (py::isinstance<py::list>(py_files_obj) || py::isinstance<py::tuple>(py_files_obj)) {
                    py::sequence seq = py_files_obj.cast<py::sequence>();
                    for (auto f : seq) {
                        try {
                            files.push_back(py::str(f));
                        } catch (const py::cast_error &e) {
                            LOG(ERROR) << "[C++] Python 文件名转换失败: " << e.what() << std::endl;
                        }
                    }
                } else {
                    LOG(ERROR) << "[C++] Python 'files' 不是 list/tuple 类型" << std::endl;
                }

                LOG(INFO) << "files = [";
                for (const auto &f : files) {
                    LOG(INFO) << f << ", ";
                }
                LOG(INFO) << "]" << std::endl;
            } else {
               LOG(ERROR) << "[C++] Python 字典中缺少 'files' 键。";
            }
        }
        // 其他返回类型
        else {
            LOG(ERROR) << "[C++] 未知的 Python 返回类型: " << std::string(py::str(result));
        }
        return {version, files};

    } catch (const py::cast_error &e) {
        LOG(ERROR) << "[C++] Python 类型转换失败: " << e.what();
        return {-2, {}};
    } catch (const py::error_already_set &e) {
        LOG(ERROR) << "[C++] 调用 _download_config_files() 失败: " << e.what();
        return {-3, {}};
    } catch (const std::exception &e) {
        LOG(ERROR) << "[C++] 未知异常: " << e.what() ;
        return {-4, {}};
    }
}

void MapConfigFileDownloaderWrapper::cleanup() noexcept {
    try {
        LOG(INFO) << "[C++] cleanup() start: Py_IsInitialized=" << Py_IsInitialized()
                  << " downloader_none=" << downloader_instance_.is_none();
        if (!Py_IsInitialized()) return;
        py::gil_scoped_acquire gil;
        // 打印线程信息
        try {
            py::gil_scoped_acquire gil;
            auto threading = py::module::import("threading");
            py::object tlist = threading.attr("enumerate")();
            LOG(INFO) << "[C++] Python threads: " << std::string(py::str(tlist)) << std::endl;
        } catch(...) {}

        // 尝试调用 stop/join（如果存在）
        if (!downloader_instance_.is_none()) {
            try {
                if (py::hasattr(downloader_instance_, "stop")) downloader_instance_.attr("stop")();
                if (py::hasattr(downloader_instance_, "join")) downloader_instance_.attr("join")();
            } catch (const py::error_already_set &e) {
                LOG(ERROR) << "[C++] error calling stop/join: " << e.what() ;
            } catch(...) { LOG(ERROR) << "[C++] unknown error calling stop/join\n"; }
        }

        // 断开引用
        try {
            downloader_instance_ = py::none();
            py_downloader_class_ = py::none();
        } catch (const py::error_already_set &e) {
            LOG(ERROR) << "[C++] py error resetting objects: " << e.what();
        }
        LOG(ERROR) << "[C++] cleanup() finished" ;
    } catch (...) {
        LOG(ERROR) << "[C++] cleanup(): unexpected error ignored\n";
    }
}


MapConfigFileDownloaderWrapper::~MapConfigFileDownloaderWrapper() {
    LOG(ERROR) << "[C++] ~MapConfigFileDownloaderWrapper() called" ;
    // 尽量捕获所有异常，防止 terminate
    try {
        // 先 cleanup Python 相关资源
        try {
            cleanup();  // cleanup 内部已做异常保护
        } catch (const std::exception &e) {
            LOG(ERROR) << "[C++] Exception in cleanup(): " << e.what() ;
        } catch (...) {
            LOG(ERROR) << "[C++] Unknown exception in cleanup()" ;
        }

        // 再安全释放 C++ 内部资源（如 nnmsg 或其他库对象）
        try {
            if (mInterface) {
                // shared_ptr 自动释放，不需要 delete
                mInterface.reset();
            }
            // 如果你还有其他库对象，也在这里 reset 或调用安全释放函数
            // e.g. nnmsg::destroy() 或类似接口
        } catch (const std::exception &e) {
            LOG(ERROR) << "[C++] Exception releasing library resources: " << e.what() ;
        } catch (...) {
            LOG(ERROR) << "[C++] Unknown exception releasing library resources";
        }

    } catch (...) {
        LOG(ERROR) << "[C++] Unexpected exception in destructor ignored" ;
    }

    LOG(INFO) << "[C++] ~MapConfigFileDownloaderWrapper() finished" ;
}

