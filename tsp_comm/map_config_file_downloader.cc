#include "map_config_file_downloader.h"

namespace py = pybind11;

MapConfigFileDownloaderWrapper::MapConfigFileDownloaderWrapper(
    const std::string &vin,
    const std::string &sn,
    const std::string &com_key)
{
    // 仅初始化一次 Python 解释器
    static bool initialized = false;
    if (!initialized) {
        py::initialize_interpreter();
        initialized = true;
    }

    try {
        // 修改 Python sys.path，确保能找到当前目录下的脚本
        py::module sys = py::module::import("sys");
        sys.attr("path").attr("append")("./");

        // 导入 Python 模块与类
        py::module downloader_module = py::module::import("map_config_file_downloader");
        py_downloader_class = downloader_module.attr("MapConfigFileDownloader");

        // 创建 Python 类实例
        downloader_instance = py_downloader_class(vin, sn, com_key);

        std::cout << "[C++] Downloader 实例创建成功" << std::endl;
    } catch (const py::error_already_set &e) {
        std::cerr << "[C++] Python import/init error: " << e.what() << std::endl;
        throw;
    }
}

void MapConfigFileDownloaderWrapper::start() {
    try {
        downloader_instance.attr("start")();
    } catch (const py::error_already_set &e) {
        std::cerr << "[C++] 调用 start() 失败: " << e.what() << std::endl;
    }
}

std::pair<int, std::vector<std::string>>
MapConfigFileDownloaderWrapper::download_config_files(double ts) {
    try {
        // 调用 Python 函数
        py::object result = downloader_instance.attr("_download_config_files")(ts);

        // 检查 Python 是否返回 None
        if (result.is_none()) {
            std::cerr << "[C++] Python 返回 None，可能下载失败或无可用配置文件。" << std::endl;
            return {-1, {}};
        }

        int version = -1;
        std::vector<std::string> files;

        // 如果返回的是字典
        if (py::isinstance<py::dict>(result)) {
            py::dict res_dict = result.cast<py::dict>();

            if (res_dict.contains("version")) {
                version = res_dict["version"].cast<int>();
            } else {
                std::cerr << "[C++] Python 字典中缺少 'version' 键。" << std::endl;
            }

            if (res_dict.contains("files")) {
                files = res_dict["files"].cast<std::vector<std::string>>();
            } else {
                std::cerr << "[C++] Python 字典中缺少 'files' 键。" << std::endl;
            }
        }
        // 如果返回的是 tuple (version, [file_list])
        else if (py::isinstance<py::tuple>(result)) {
            py::tuple res_tuple = result.cast<py::tuple>();
            if (res_tuple.size() >= 2) {
                version = res_tuple[0].cast<int>();
                files = res_tuple[1].cast<std::vector<std::string>>();
            } else {
                std::cerr << "[C++] Python 返回的 tuple 长度不足 2。" << std::endl;
            }
        }
        // 其他返回类型
        else {
            std::cerr << "[C++] 未知的 Python 返回类型: "
                      << std::string(py::str(result)) << std::endl;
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
    // 不调用 py::finalize_interpreter()，防止多线程或多实例崩溃
}
