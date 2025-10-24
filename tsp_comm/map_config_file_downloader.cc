#include "map_config_file_downloader.h"

namespace py = pybind11;

MapConfigFileDownloaderWrapper::MapConfigFileDownloaderWrapper()
{
    // 仅初始化一次 Python 解释器
    //static bool initialized = false;
    //if (!initialized) {
    //    py::initialize_interpreter();
    //    initialized = true;
    //}

    try {
        // 修改 Python sys.path，确保能找到当前目录下的脚本
        py::module sys = py::module::import("sys");
        sys.attr("path").attr("append")("./");

        // 导入 Python 模块与类
        py::module downloader_module = py::module::import("map_config_file_downloader");
        py_downloader_class_         = downloader_module.attr("MapConfigFileDownloader");
    } catch (const py::error_already_set &e) {
        std::cerr << "[C++] Python import/init error: " << e.what() << std::endl;
        py_downloader_class_ = py::none();
	}
}


int MapConfigFileDownloaderWrapper::Init() {
    mInterface = minieye::dolink::ISysInfoInterface::GetInstance();
    if (!mInterface) {
        std::cerr << "ISysInfoInterface::GetInstance() failed" << std::endl;
        return -1;
    }
    if (mInterface->Init() != 0) {
        std::cout << "init failed" << std::endl;
        return -1;
    }
	downloader_instance_ = py::none();  
    std::vector<char> value(128);
    int iRet = mInterface->GetSN(value);
    if (iRet != 0) {
		std::cerr << "GetSN failed\n"; 
		return -1; 
	}
    sn_ = vectorToASCIIString(value);
	
	memset(value.data(), 0, value.size());
    iRet = mInterface->GetVIN(value);
    if (iRet != 0) { 
		std::cerr << "GetVIN failed\n"; 
		return -1; 
	}
    vin_ = vectorToASCIIString(value);
	
    uint8_t type = 3;
    iRet = mInterface->GetEnvInfo(type);
    if (iRet != 0) { 
		std::cerr << "GetEnvInfo failed\n"; 
		return -1; 
	}
    std::cout<<"env type="<<static_cast<int>(type)<<std::endl;
    env_ = (type == static_cast<uint8_t>(Env::P)) ? "p" :
           (type == static_cast<uint8_t>(Env::PP)) ? "pp" : "qa";

    uint64_t valid_utc = 0;
	memset(value.data(), 0, value.size());
    iRet = mInterface->GetCommunicationToken(value, valid_utc);
    if (iRet != 0) { 
		std::cerr << "GetCommunicationToken failed\n"; 
		return -1; 
	}
	//com_key_.assign(value.begin(), value.end());
    com_key_ = vectorToHexString(value);
    
	//vin_ = "ROXTEST0123456786";
	//sn_  = "111111";
	//env_ = "qa";
    std::cout << "vin_    = " << vin_ << "\n"
              << "sn_     = " << sn_ << "\n"
              << "com_key_= " << com_key_ << "\n"
              << "env_    = " << env_ << std::endl;

    if (py_downloader_class_.is_none()) {
        std::cerr << "[C++] py_downloader_class_ invalid — call .\n";
        return -1;
    }
    // 创建 Python 类实例
    try {
        // 使用位置参数实例化 Python 类
        downloader_instance_ = py_downloader_class_(vin_, sn_, com_key_, env_);
        std::cout << "[C++] Downloader 实例创建成功" << std::endl;
    } catch (const py::error_already_set& e) {
        std::cerr << "[C++] Python 初始化失败: " << e.what() << std::endl;
        downloader_instance_ = py::none();
        return -1;
    }

    std::cout << "[C++] Downloader 实例创建成功" << std::endl;
    return 0;
}

void MapConfigFileDownloaderWrapper::start() {
    if (downloader_instance_.is_none()) {
        std::cerr << "[C++] Downloader instance invalid" << std::endl;
        return;
    }

    try {
        downloader_instance_.attr("start")();
    } catch (const py::error_already_set& e) {
        std::cerr << "[C++] 调用 start() 失败: " << e.what() << std::endl;
    }
}

std::pair<int, std::vector<std::string>>
MapConfigFileDownloaderWrapper::download_config_files(double ts) {
    if (downloader_instance_.is_none()) {
        std::cerr << "[C++] Downloader instance invalid — call Init() and check return value before usage.\n";
        return {-1, {}};
    }
    try {
        // 调用 Python 函数
        py::object result = downloader_instance_.attr("_download_config_files")(ts);

        // 检查 Python 是否返回 None
        if (result.is_none()) {
            std::cerr << "[C++] Python 返回 None，可能下载失败或无可用配置文件。" << std::endl;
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
                    std::cout << "version=" << version << std::endl;
                } catch (const py::cast_error &e) {
                    std::cerr << "[C++] Python version 转换失败: " << e.what() << std::endl;
                }
            } else {
                std::cerr << "[C++] Python 字典中缺少 'version' 键。" << std::endl;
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
                            std::cerr << "[C++] Python 文件名转换失败: " << e.what() << std::endl;
                        }
                    }
                } else {
                    std::cerr << "[C++] Python 'files' 不是 list/tuple 类型" << std::endl;
                }

                std::cout << "files = [";
                for (const auto &f : files) {
                    std::cout << f << ", ";
                }
                std::cout << "]" << std::endl;
            } else {
                std::cerr << "[C++] Python 字典中缺少 'files' 键。" << std::endl;
            }
        }
        // 如果返回的是 tuple (version, [file_list])
        else if (py::isinstance<py::tuple>(result)) {
            py::tuple res_tuple = result.cast<py::tuple>();
            if (res_tuple.size() >= 2) {
                try {
                    version = py::int_(res_tuple[0]);
                } catch (const py::cast_error &e) {
                    std::cerr << "[C++] Python tuple version 转换失败: " << e.what() << std::endl;
                }

                py::object py_files_obj = res_tuple[1];
                if (py::isinstance<py::list>(py_files_obj) || py::isinstance<py::tuple>(py_files_obj)) {
                    py::sequence seq = py_files_obj.cast<py::sequence>();
                    for (auto f : seq) {
                        try {
                            files.push_back(py::str(f));
                        } catch (const py::cast_error &e) {
                            std::cerr << "[C++] Python tuple 文件名转换失败: " << e.what() << std::endl;
                        }
                    }
                } else {
                    std::cerr << "[C++] Python tuple 第二个元素不是 list/tuple" << std::endl;
                }
            } else {
                std::cerr << "[C++] Python tuple 长度不足 2" << std::endl;
            }
        }
        // 其他返回类型
        else {
            std::cerr << "[C++] 未知的 Python 返回类型: " << std::string(py::str(result)) << std::endl;
        }
        return {version, files};

    } catch (const py::cast_error &e) {
        std::cerr << "[C++] Python 类型转换失败: " << e.what() << std::endl;
        return {-2, {}};
    } catch (const py::error_already_set &e) {
        std::cerr << "[C++] 调用 _download_config_files() 失败: " << e.what() << std::endl;
        return {-3, {}};
    } catch (const std::exception &e) {
        std::cerr << "[C++] 未知异常: " << e.what() << std::endl;
        return {-4, {}};
    }
}


MapConfigFileDownloaderWrapper::~MapConfigFileDownloaderWrapper() {
    std::cout << "[C++] ~MapConfigFileDownloaderWrapper() called" << std::endl;
    try {
        if (!downloader_instance_.is_none()) {
            // 安全释放 Python 对象
            py::object tmp = std::move(downloader_instance_);
            tmp = py::none();
        }
    } catch (const std::exception &e) {
        std::cerr << "[C++] Exception in destructor: " << e.what() << std::endl;
    } catch (...) {
        std::cerr << "[C++] Unknown exception in destructor" << std::endl;
    }
}