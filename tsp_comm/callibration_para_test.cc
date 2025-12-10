#include "calibration_param_upload_download_interface.h"
#include <unistd.h>
int main(int argc,char *argv[]){
    auto interface  = rox::tsp_comm::ICalibrationParamUploadDownloadInterface::GetInstance();
    interface->init();
    while(1){
        interface->calibrationParamUpload("/userdata/calibration/release.tar.gz","9272cbdf5461ce854905dbf3897a22fd");
        //interface->calibrationParamDownload();
        //interface->calibrationParamQuery();
        sleep(5);
    }

}