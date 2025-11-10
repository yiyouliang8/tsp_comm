#include <iostream>
#include "map_config_file_downloader.h"  // 或者直接把类放同一文件里

int main() {
    std::cout << "Starting downloader test..." << std::endl;
    MapConfigFileDownloaderWrapper downloader("VIN001", "SN001", "deadbeef12345678");

    auto result = downloader.download_config_files(1234567890.0);
    std::cout << "Version: " << result.first << std::endl;
    for (auto &f : result.second) {
        std::cout << "Extracted: " << f << std::endl;
    }
    return 0;
}

