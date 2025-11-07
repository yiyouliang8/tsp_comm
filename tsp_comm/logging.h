#pragma once
#include <glog/logging.h>
#include <pybind11/embed.h>
#include <mutex>
#include <fstream>
#include <chrono>
#include <ctime>
#include <iomanip>
#include <sstream>
#include <sys/stat.h>
#include <sys/types.h>
#include <stdexcept>

namespace glog_python_logging {

class DailyRollingLogSink : public google::LogSink {
public:
    DailyRollingLogSink(const std::string& app_name, const std::string& log_dir)
        : app_name_(app_name), log_dir_(log_dir),
          log_file_(nullptr), max_file_size_bytes_(10 * 1024 * 1024) // 10MB
    {
        std::call_once(init_flag_, [this]() {
            if (!Py_IsInitialized()) {
                throw std::runtime_error("Python interpreter must be initialized before creating DailyRollingLogSink");
            }
            TryBindPython();
            OpenLogFile();
        });
    }

    ~DailyRollingLogSink() override {
        std::call_once(close_flag_, [this]() {
            CloseLogFile();
        });
    }

    void send(google::LogSeverity severity, const char* full_filename, const char* base_filename,
              int line, const struct ::tm* tm_time, const char* message, size_t message_len) override
    {
        std::lock_guard<std::mutex> lock(mutex_);
        CheckDateOrSizeRollOver(tm_time);

        auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        int milli = static_cast<int>(now_ms % 1000);

        std::ostringstream oss;
        oss << "[" << std::put_time(tm_time, "%Y-%m-%d %H:%M:%S")
            << "." << std::setw(3) << std::setfill('0') << milli << "]"
            << " [" << SeverityName(severity) << "]"
            << " [TID:" << std::this_thread::get_id() << "]"
            << " [" << base_filename << ":" << line << "] "
            << std::string(message, message_len) << "\n";

        if (log_file_) {
            fwrite(oss.str().c_str(), 1, oss.str().size(), log_file_);
            fflush(log_file_);
        }
    }

    std::string CurrentLogFile() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return current_filename_.empty() ? "<no log file>" : current_filename_;
    }

private:
    void TryBindPython() {
        std::lock_guard<std::mutex> lk(bind_mutex_);
        if (python_bound_) return;

        try {
            pybind11::gil_scoped_acquire gil;
            BindPythonLoggingImpl();
            python_bound_ = true;
        } catch (const std::exception& e) {
            LOG(ERROR) << "Failed to bind Python logging: " << e.what();
        }
    }

    void BindPythonLoggingImpl() {
        namespace py = pybind11;
        py::module builtins = py::module::import("builtins");

        // C++ -> Python logging 桥接
        builtins.attr("py_log_to_glog") = py::cpp_function(
            [](const std::string &msg, const std::string &level,
               const std::string &file, int line) {
                if (level == "DEBUG")
                    LOG(INFO) << "[PYTHON-DEBUG] [" << file << ":" << line << "] " << msg;
                else if (level == "INFO")
                    LOG(INFO) << "[PYTHON] [" << file << ":" << line << "] " << msg;
                else if (level == "WARNING")
                    LOG(WARNING) << "[PYTHON-WARN] [" << file << ":" << line << "] " << msg;
                else if (level == "ERROR")
                    LOG(ERROR) << "[PYTHON-ERROR] [" << file << ":" << line << "] " << msg;
                else
                    LOG(INFO) << "[PYTHON] [" << file << ":" << line << "] " << msg;
            });

        py::exec(R"(
import logging

class GlogHandler(logging.Handler):
    def emit(self, record):
        try:
            msg = self.format(record)
            py_log_to_glog(msg, record.levelname, record.pathname, record.lineno)
        except Exception as e:
            py_log_to_glog(f"[PYTHON-HANDLER-ERROR] {e}", "ERROR", "<unknown>", 0)

root_logger = logging.getLogger()
root_logger.setLevel(logging.DEBUG)

# 仅绑定一次 handler
if not any(isinstance(h, GlogHandler) for h in root_logger.handlers):
    handler = GlogHandler()
    formatter = logging.Formatter('%(asctime)s - %(levelname)s - %(name)s - %(filename)s:%(lineno)d - %(message)s')
    handler.setFormatter(formatter)
    root_logger.addHandler(handler)
)", py::globals());
    }

    void OpenLogFile() {
        char timebuf[32];
        std::time_t t = std::time(nullptr);
        std::tm* tm = std::localtime(&t);
        std::strftime(timebuf, sizeof(timebuf), "%Y%m%d%H%M%S", tm);

        current_date_ = std::string(timebuf, 10);
        current_filename_ = log_dir_ + "/" + app_name_ + "_" + timebuf + ".log";

        mkdir(log_dir_.c_str(), 0755);

        log_file_ = fopen(current_filename_.c_str(), "a");
        if (!log_file_) {
            fprintf(stderr, "Failed to open log file: %s\n", current_filename_.c_str());
        } else {
            setvbuf(log_file_, nullptr, _IOLBF, 0);
            fprintf(stdout, "[LOG INIT] %s\n", current_filename_.c_str());
        }
    }

    void CloseLogFile() {
        if (log_file_) {
            fclose(log_file_);
            log_file_ = nullptr;
        }
    }

    void CheckDateOrSizeRollOver(const struct tm* tm_time) {
        char datebuf[32];
        std::strftime(datebuf, sizeof(datebuf), "%Y-%m-%d", tm_time);
        std::string cur_date(datebuf);

        bool need_roll = false;
        if (cur_date != current_date_) {
            current_date_ = cur_date;
            need_roll = true;
        } else if (log_file_ && GetFileSize(current_filename_) > max_file_size_bytes_) {
            need_roll = true;
        }

        if (need_roll) {
            CloseLogFile();
            OpenLogFile();
        }
    }

    static size_t GetFileSize(const std::string& path) {
        struct stat st;
        if (stat(path.c_str(), &st) == 0)
            return st.st_size;
        return 0;
    }

    std::string SeverityName(google::LogSeverity sev) {
        switch (sev) {
            case google::GLOG_INFO:    return "INFO";
            case google::GLOG_WARNING: return "WARN";
            case google::GLOG_ERROR:   return "ERROR";
            case google::GLOG_FATAL:   return "FATAL";
            default: return "UNKNOWN";
        }
    }

private:
    std::string app_name_;
    std::string log_dir_;
    std::string current_date_;
    std::string current_filename_;
    FILE* log_file_;
    mutable std::mutex mutex_;
    std::mutex bind_mutex_;
    bool python_bound_ = false;
    const size_t max_file_size_bytes_;

    // 保证 Sink 初始化/关闭只执行一次
    std::once_flag init_flag_;
    std::once_flag close_flag_;
};

} // namespace glog_python_logging
