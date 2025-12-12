#include "calibration_param_upload_download_interface.h"
#include <unistd.h>
#include <glog/logging.h>
#include <csignal>
void signal_handler_main(int sig) {
     exit(0);
}

int main(int argc,char *argv[]){
    std::signal(SIGINT,  signal_handler_main);
    std::signal(SIGTERM, signal_handler_main);
    auto interface  = rox::tsp_comm::ICalibrationParamUploadDownloadInterface::GetInstance();
    google::InitGoogleLogging("CalibrationParamUploadDownload");

    interface->init();
    std::string outMd5;
    while(1){
        interface->calibrationParamUpload("/userdata/calibration/release.tar.gz","9272cbdf5461ce854905dbf3897a22fd");
        sleep(5);
        interface->calibrationParamDownload("/log/rox/", outMd5);
        sleep(5);
        interface->calibrationParamQuery(); 
        sleep(5);
    }
}