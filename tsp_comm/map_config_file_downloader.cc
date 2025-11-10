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
        py::gil_scoped_acquire gil;
        // 修改 Python sys.path，确保能找到当前目录下的脚本
        py::module sys = py::module::import("sys");
        sys.attr("path").attr("append")("./");

        // 导入 Python 模块与类
        py::module downloader_module = py::module::import("map_config_file_downloader");
        py_downloader_class_         = downloader_module.attr("MapConfigFileDownloader");
    } catch (const py::error_already_set &e) {
        std::cerr << "[C++] Python import/init error: " << e.what() << std::endl;
        py_downloader_class_ = py::none();
    } catch (...) {
        std::cerr << "[C++] Unknown error when importing Python module\n";
        py_downloader_class_ = py::none();
    }
}


int MapConfigFileDownloaderWrapper::Init() {
    bInitSuccess_ = false;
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
    
    //valid_utc 过期判断
    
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
        py::gil_scoped_acquire gil;
        // 使用位置参数实例化 Python 类
        downloader_instance_ = py_downloader_class_(vin_, sn_, com_key_, env_);
        std::cout << "[C++] Downloader 实例创建成功" << std::endl;
    } catch (const py::error_already_set& e) {
        std::cerr << "[C++] Python 初始化失败: " << e.what() << std::endl;
        return -1;
    }
    bInitSuccess_ = true;
    std::cout << "[C++] Downloader 实例创建成功" << std::endl;
    return 0;
}

void MapConfigFileDownloaderWrapper::start() {
    if (downloader_instance_.is_none()) {
        std::cerr << "[C++] Downloader instance invalid" << std::endl;
        return;
    }

    try {
         py::object result = downloader_instance_.attr("start")();
    } catch (const py::error_already_set& e) {
        std::cerr << "[C++] 调用 start() 失败: " << e.what() << std::endl;
    }
}


/**
 * @brief 安全地调用 Python try_download_once()
 * @return (version, files)
 */
std::pair<int, std::vector<std::string>> MapConfigFileDownloaderWrapper::try_download_once() {
    if (downloader_instance_.is_none()) {
        std::cerr << "[C++] Downloader instance invalid" << std::endl;
        return {-1, {}};
    }

    try {
        py::object result = downloader_instance_.attr("try_download_once")();

        // Python 返回 None
        if (result.is_none()) {
            std::cout << "[C++] Python 返回 None，无新文件" << std::endl;
            return {-1, {}};
        }

        // 检查是否是字典
        if (!py::isinstance<py::dict>(result)) {
            std::cerr << "[C++] Python 返回类型错误: " << std::string(py::str(result)) << std::endl;
            return {-1, {}};
        }

        py::dict result_dict = result.cast<py::dict>();

        int version = -1;
        std::vector<std::string> files;

        // version
        if (result_dict.contains("version")) {
            try {
                version = py::int_(result_dict["version"]);
                std::cout << "version=" << version << std::endl;
            } catch (const py::cast_error &e) {
                std::cerr << "[C++] Python version 转换失败: " << e.what() << std::endl;
            }
        } else {
            std::cerr << "[C++] Python 字典中缺少 'version' 键。" << std::endl;
        }

        // files
        if (result_dict.contains("files")) {
            py::object py_files_obj = result_dict["files"];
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
        }

        // 别忘了闭合 try 块
        return {version, files};

    } catch (const py::error_already_set& e) {
        std::cerr << "[C++] 调用 try_download_once() 失败: " << e.what() << std::endl;
        return {-1, {}};
    } catch (...) {
        std::cerr << "[C++] 未知异常 in try_download_once()" << std::endl;
        return {-1, {}};
    }
}

void MapConfigFileDownloaderWrapper::run_loop(int interval_seconds) {
    std::cout << "[C++] 启动循环检测配置文件..." << std::endl;
    std::signal(SIGINT,  signal_handler);
    std::signal(SIGTERM, signal_handler);
    while (keep_running) {
        auto [version, files] = try_download_once();

        if (version > 0 && !files.empty()) {
            std::cout << "[C++] 检测到新文件，准备发布..." << std::endl;
            //publish_new_files(version, files);
        } else if (version < 0) {
            std::cerr << "[C++] 下载失败或返回无效版本" << std::endl;
        }

        std::this_thread::sleep_for(std::chrono::seconds(interval_seconds));
    }

    std::cout << "[C++] 退出循环。" << std::endl;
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

void MapConfigFileDownloaderWrapper::cleanup() noexcept {
    try {
        std::cerr << "[C++] cleanup() start: Py_IsInitialized=" << Py_IsInitialized()
                  << " downloader_none=" << downloader_instance_.is_none() << std::endl;
        if (!Py_IsInitialized()) return;
        py::gil_scoped_acquire gil;
        // 打印线程信息
        try {
            py::gil_scoped_acquire gil;
            auto threading = py::module::import("threading");
            py::object tlist = threading.attr("enumerate")();
            std::cout << "[C++] Python threads: " << std::string(py::str(tlist)) << std::endl;
        } catch(...) {}

        // 尝试调用 stop/join（如果存在）
        if (!downloader_instance_.is_none()) {
            try {
                if (py::hasattr(downloader_instance_, "stop")) downloader_instance_.attr("stop")();
                if (py::hasattr(downloader_instance_, "join")) downloader_instance_.attr("join")();
            } catch (const py::error_already_set &e) {
                std::cerr << "[C++] error calling stop/join: " << e.what() << std::endl;
            } catch(...) { std::cerr << "[C++] unknown error calling stop/join\n"; }
        }

        // 断开引用
        try {
            downloader_instance_ = py::none();
            py_downloader_class_ = py::none();
        } catch (const py::error_already_set &e) {
            std::cerr << "[C++] py error resetting objects: " << e.what() << std::endl;
        }
        std::cerr << "[C++] cleanup() finished" << std::endl;
    } catch (...) {
        std::cerr << "[C++] cleanup(): unexpected error ignored\n";
    }
}


MapConfigFileDownloaderWrapper::~MapConfigFileDownloaderWrapper() {
    std::cerr << "[C++] ~MapConfigFileDownloaderWrapper() called" << std::endl;
    // 尽量捕获所有异常，防止 terminate
    try {
        // 先 cleanup Python 相关资源
        try {
            cleanup();  // cleanup 内部已做异常保护
        } catch (const std::exception &e) {
            std::cerr << "[C++] Exception in cleanup(): " << e.what() << std::endl;
        } catch (...) {
            std::cerr << "[C++] Unknown exception in cleanup()" << std::endl;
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
            std::cerr << "[C++] Exception releasing library resources: " << e.what() << std::endl;
        } catch (...) {
            std::cerr << "[C++] Unknown exception releasing library resources" << std::endl;
        }

    } catch (...) {
        std::cerr << "[C++] Unexpected exception in destructor ignored" << std::endl;
    }

    std::cerr << "[C++] ~MapConfigFileDownloaderWrapper() finished" << std::endl;
}

