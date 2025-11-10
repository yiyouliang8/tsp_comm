#include <iostream>
#include "map_config_file_downloader.h" 

int main() {
    std::cout << "Starting downloader test..." << std::endl;
    py::scoped_interpreter guard{};
    MapConfigFileDownloaderWrapper downloader;

    if (downloader.Init() == 0) {
    #if 0
        auto result = downloader.download_config_files(1761123710998.0);

        std::cout << "Version: " << result.first << std::endl;

        if (result.first < 0) {
            std::cerr << "[C++] Download failed or returned invalid version (-1)" << std::endl;
            downloader.cleanup(); 
            return -1;
        }

        if (result.second.empty()) {
            std::cerr << "[C++] No files were downloaded, skipping extraction" << std::endl;
            downloader.cleanup();
            return 0;
        }

        for (auto &f : result.second) {
            std::cout << "Extracted: " << f << std::endl;
        }
    #endif
        downloader.start();
    } else {
        std::cerr << "downloader.Init() failed" << std::endl;
        downloader.cleanup();
    }
    downloader.cleanup(); 
    return 0;
}

