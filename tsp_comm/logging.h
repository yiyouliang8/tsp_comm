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
#include <algorithm>
#include <dirent.h>
#include <unistd.h>

namespace glog_python_logging {

class DailyRollingLogSink : public google::LogSink {
public:
    // 获取单例
    static DailyRollingLogSink* InstancePtr(const std::string& app_name,const std::string& log_dir="/log/rox/") {
        static std::atomic<DailyRollingLogSink*> instance{nullptr};
        static std::mutex init_mutex;
        
        DailyRollingLogSink* tmp = instance.load(std::memory_order_acquire);
        if (tmp == nullptr) {
            std::lock_guard<std::mutex> lock(init_mutex);
            tmp = instance.load(std::memory_order_relaxed);
            if (tmp == nullptr) {
                tmp = new DailyRollingLogSink(app_name, log_dir);
                instance.store(tmp, std::memory_order_release);

                // 注册到glog
                google::AddLogSink(tmp);
            }
        }
        return tmp;
    }


    // 删除拷贝构造和赋值
    DailyRollingLogSink(const DailyRollingLogSink&) = delete;
    DailyRollingLogSink& operator=(const DailyRollingLogSink&) = delete;

    ~DailyRollingLogSink() override {
        google::RemoveLogSink(this);
        CloseLogFile();
    }

    // glog 回调
    void send(google::LogSeverity severity, const char* full_filename, const char* base_filename,
              int line, const struct ::tm* tm_time, const char* message, size_t message_len) override
    {
        // 尝试获取锁，如果失败直接返回，不记录任何内容
        std::unique_lock<std::mutex> lock(mutex_, std::try_to_lock);
        if (!lock.owns_lock()) {
            // 只记录跳过次数，但不要输出到stderr（可能引起递归）
            static std::atomic<int> skip_count{0};
            skip_count.fetch_add(1, std::memory_order_relaxed);
            return;
        }

        try {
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
        } catch (const std::exception& e) {
            // 即使日志记录失败，也不要在日志回调中抛出异常
            // 可以输出到stderr，但这是最后的手段
            const char* error_msg = "[LOGGER] Failed to write log entry\n";
            fwrite(error_msg, 1, strlen(error_msg), stderr);
        }
    }

    void CleanOldLogs() {
        std::lock_guard<std::mutex> lock(mutex_);
        
        std::vector<std::pair<time_t, std::string>> log_files;
        
        // 扫描日志目录
        DIR* dir = opendir(log_dir_.c_str());
        if (!dir) {
            fprintf(stderr, "Failed to open log directory: %s\n", log_dir_.c_str());
            return;
        }
        
        struct dirent* entry;
        std::string prefix = app_name_ + "_";
        while ((entry = readdir(dir)) != nullptr) {
            std::string filename = entry->d_name;
            
            // 只处理以程序名开头的 .log 文件
            if (filename.find(prefix) == 0 && filename.find(".log") != std::string::npos) {
                std::string full_path = log_dir_ + "/" + filename;
                struct stat file_stat;
                if (stat(full_path.c_str(), &file_stat) == 0) {
                    // 跳过当前正在写入的文件
                    if (full_path != current_filename_) {
                        log_files.emplace_back(file_stat.st_mtime, full_path);
                    }
                }
            }
        }
        closedir(dir);

        // 按修改时间排序（最旧的在前面）
        std::sort(log_files.begin(), log_files.end(),
                 [](const auto& a, const auto& b) {
                     return a.first < b.first;
                 });
        
        // 删除多余的旧文件（保留 max_files - 1 个，因为当前文件也算一个）
        int files_to_keep = max_log_files_ - 1;
        if (log_files.size() > files_to_keep) {
            for (size_t i = 0; i < log_files.size() - files_to_keep; ++i) {
                if (remove(log_files[i].second.c_str()) == 0) {
                    fprintf(stderr, "Deleted old log file: %s\n", log_files[i].second.c_str());
                } else {
                    fprintf(stderr, "Failed to delete old log file: %s\n", log_files[i].second.c_str());
                }
            }
        }
    }

    std::string CurrentLogFile() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return current_filename_.empty() ? "<no log file>" : current_filename_;
    }

    // Python logging 绑定
    void BindPythonLogging() {
        std::lock_guard<std::mutex> lock(python_bind_mutex_);
        static bool initialized = false;
        if (initialized) return;
        initialized = true;
        namespace py = pybind11;
        if (!Py_IsInitialized()) return;

        py::gil_scoped_acquire gil;
        py::module builtins = py::module::import("builtins");

        // C++桥接函数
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

        // Python logging handler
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

# 仅绑定一次
if not any(isinstance(h, GlogHandler) for h in root_logger.handlers):
    handler = GlogHandler()
    formatter = logging.Formatter('%(asctime)s - %(levelname)s - %(name)s - %(filename)s:%(lineno)d - %(message)s')
    handler.setFormatter(formatter)
    root_logger.addHandler(handler)
else:
     print("Logging handlers already exist!")

# 禁止日志向上级传播到默认 stderr
root_logger.propagate = False
)", py::globals());

    }

private:
    DailyRollingLogSink(const std::string& app_name, const std::string& log_dir)
        : app_name_(app_name), log_dir_(log_dir),
          log_file_(nullptr), max_file_size_bytes_(30 * 1024 * 1024), max_log_files_(15)
    {
        BindPythonLogging();
        CleanOldLogs();
        OpenLogFile();
    }

    void CheckDateOrSizeRollOver(const struct tm* tm_time) {
        char datebuf[32];
        std::strftime(datebuf, sizeof(datebuf),"%Y%m%d", tm_time);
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
            CleanOldLogs();
            OpenLogFile();
        }
    }

    void OpenLogFile() {
        if (log_file_) return;  // 防重复打开
        char timebuf[32];
        std::time_t t = std::time(nullptr);
        std::tm* tm = std::localtime(&t);
        std::strftime(timebuf, sizeof(timebuf), "%Y%m%d_%H%M%S", tm);

        current_date_ = std::string(timebuf, 8);
        current_filename_ = log_dir_ + "/" + app_name_ + "_" + timebuf + ".log";

        mkdir(log_dir_.c_str(), 0755);

        if (!log_file_) {
            log_file_ = fopen(current_filename_.c_str(), "a");
            if (!log_file_) {
                fprintf(stderr, "Failed to open log file: %s\n", current_filename_.c_str());
            } else {
                setvbuf(log_file_, nullptr, _IOLBF, 0);
            }
        }
    }

    void CloseLogFile() {
        if (log_file_) {
            fclose(log_file_);
            log_file_ = nullptr;
        }
    }

    static size_t GetFileSize(const std::string& path) {
        struct stat st;
        if (stat(path.c_str(), &st) == 0) return st.st_size;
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
    size_t max_file_size_bytes_;
    size_t max_log_files_ = 15;
    mutable std::mutex mutex_;
    std::mutex python_bind_mutex_;
};

} // namespace glog_python_logging
