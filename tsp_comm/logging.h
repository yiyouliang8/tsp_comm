// logging.h (或 logging.cc) 的必要头
#include <glog/logging.h>
#include <pybind11/pybind11.h>
#include <Python.h> // for Py_IsInitialized()
#include <mutex>
#include <map>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <thread>
#include <chrono>
#include <ctime>

namespace glog_python_logging {

class DailyRollingLogSink : public google::LogSink {
public:
    DailyRollingLogSink(const std::string& app_name, const std::string& log_dir)
        : app_name_(app_name), log_dir_(log_dir), python_bound_(false) {
        // 仅做非 Python 依赖的初始化
        OpenLogFiles();
        // 如果 Python 已经初始化（极少数场景），则立即绑定
        if (Py_IsInitialized()) {
            TryBindPython();
        }
    }

    ~DailyRollingLogSink() override {
        // remove sink before closing files
        google::RemoveLogSink(this);
        CloseLogFiles();
    }

    // 安全调用：只有在确认 Python 初始化后从 main 处调用
    void TryBindPython() {
        // idempotent
        std::lock_guard<std::mutex> lk(bind_mutex_);
        if (python_bound_) return;

        // double-check Py_IsInitialized
        if (!Py_IsInitialized()) return;

        try {
            py::gil_scoped_acquire gil; // 安全地获取 GIL
            BindPythonLoggingImpl();
            python_bound_ = true;
        } catch (const std::exception& e) {
            LOG(ERROR) << "Failed to bind python logging: " << e.what();
        } catch (...) {
            LOG(ERROR) << "Unknown error while binding python logging";
        }
    }

    // glog 回调：线程安全写入到文件
    void send(google::LogSeverity severity, const char* full_filename, const char* base_filename,
              int line, const struct ::tm* tm_time, const char* message, size_t message_len) override 
    {
        std::lock_guard<std::mutex> lock(mutex_);
        EnsureLogFileForDate(tm_time);

        // 构造友好时间格式，包含毫秒（用系统时间获取毫秒）
        auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()
        ).count();
        int milli = static_cast<int>(now_ms % 1000);

        std::ostringstream oss;
        oss << "[" << std::put_time(tm_time, "%Y-%m-%d %H:%M:%S")
            << "." << std::setw(3) << std::setfill('0') << milli << "]"
            << " [" << SeverityName(severity) << "]"
            << " [TID:" << std::this_thread::get_id() << "]"
            << " [" << base_filename << ":" << line << "] "
            << std::string(message, message_len) << "\n";

        FILE* target = GetLogFileForSeverity(severity);
        if (target) {
            fwrite(oss.str().c_str(), 1, oss.str().size(), target);
            fflush(target);
        }
    }

private:
    // open/close/rotate helpers
    void OpenLogFiles() {
        // 简化示例：打开按 severity 的文件流，文件名按日期在 EnsureLogFileForDate 中管理
        log_files_.clear();
        log_files_[google::GLOG_INFO] = nullptr;
        log_files_[google::GLOG_WARNING] = nullptr;
        log_files_[google::GLOG_ERROR] = nullptr;
        log_files_[google::GLOG_FATAL] = nullptr;

        // 初始打开（使用当前日期）
        auto t = std::time(nullptr);
        EnsureLogFileForDate(std::localtime(&t));
    }

    void CloseLogFiles() {
        for (auto &p : log_files_) {
            if (p.second) {
                fclose(p.second);
                p.second = nullptr;
            }
        }
    }

    FILE* GetLogFileForSeverity(google::LogSeverity severity) {
        auto it = log_files_.find(severity);
        if (it != log_files_.end()) return it->second;
        // fallback
        return log_files_[google::GLOG_INFO];
    }

    std::string SeverityName(google::LogSeverity sev) {
        switch (sev) {
            case google::GLOG_INFO: return "INFO";
            case google::GLOG_WARNING: return "WARN";
            case google::GLOG_ERROR: return "ERROR";
            case google::GLOG_FATAL: return "FATAL";
            default: return "UNKNOWN";
        }
    }

    void EnsureLogFileForDate(const struct tm* tm_time) {
        // 简单实现：如果是新的一天则 rollover
        char datebuf[32];
        std::strftime(datebuf, sizeof(datebuf), "%Y-%m-%d", tm_time);
        std::string curdate(datebuf);
        if (curdate != current_date_) {
            // close old & open new files
            CloseLogFiles();
            for (auto &p: log_files_) p.second = nullptr;
            current_date_ = curdate;
        }
        // 如果未打开则打开
        for (auto &p : log_files_) {
            if (!p.second) {
                std::string fname = log_dir_ + "/" + app_name_ + "." + current_date_ + "." + SeverityName(p.first) + ".log";
                // 使用 "a" 模式追加
                p.second = fopen(fname.c_str(), "a");
                if (!p.second) {
                    // 回退到 stderr 时记录
                    fprintf(stderr, "Failed to open log file %s\n", fname.c_str());
                }
            }
        }
    }

    // 真正做 python 绑定的实现（仅在持有 GIL 的情况下调用）
    void BindPythonLoggingImpl() {
        namespace py = pybind11;
        // 将 C++ 的回调暴露给 Python
        py::module builtins = py::module::import("builtins");
        builtins.attr("py_log_to_glog") = py::cpp_function([this](const std::string &msg) {
            // Python 日志传入后作为 INFO 写入 glog（也可解析级别）
            LOG(INFO) << "[PYTHON] " << msg;
        });

        // 在 Python 中安装 handler
        py::exec(R"(
import logging
class GlogHandler(logging.Handler):
    def emit(self, record):
        try:
            msg = self.format(record)
        except Exception:
            msg = str(record)
        # call the C++ exposed function
        py_log_to_glog(msg)

logger = logging.getLogger()
if not any(isinstance(h, GlogHandler) for h in logger.handlers):
    handler = GlogHandler()
    formatter = logging.Formatter('[PYTHON] %(asctime)s - %(levelname)s - %(name)s - %(message)s')
    handler.setFormatter(formatter)
    logger.addHandler(handler)
)", py::globals());
    }

private:
    std::string app_name_;
    std::string log_dir_;
    std::mutex mutex_;
    std::mutex bind_mutex_;
    bool python_bound_;
    std::string current_date_;
    std::map<int, FILE*> log_files_;
};
} // namespace glog_python_logging

