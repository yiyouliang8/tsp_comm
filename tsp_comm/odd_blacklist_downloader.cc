#include <iostream>
#include "map_config_file_downloader.h" 
#include "logging.h"

bool gKeep_running;
void signal_handler_main(int signal) {
    std::cout << "\n[C++] Caught signal " << signal << ", exiting..." << std::endl;
    gKeep_running = false;
}

int main(int argc, char* argv[]) {
    glog_python_logging::DailyRollingLogSink sink(argv[0], "/log/qcraft");
    google::AddLogSink(&sink);

    LOG(INFO)<<"Starting map_config_file_downloader...";
    std::signal(SIGINT,  signal_handler_main);
    std::signal(SIGTERM, signal_handler_main);
    gKeep_running = true;
    py::scoped_interpreter guard{};
    MapConfigFileDownloaderWrapper downloader;
    downloader.Init();
    while (!downloader.InitSuccess() && gKeep_running){
        std::cerr << "downloader.Init() failed ,wait 120s retry Init" << std::endl;
        sleep(120);
        downloader.Init();
    }
    std::cout << "downloader.Init() success" << std::endl;
    downloader.start();
    downloader.cleanup(); 
    return 0;
}

