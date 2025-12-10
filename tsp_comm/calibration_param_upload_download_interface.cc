#include "calibration_param_upload_download_interface.h"
#include "calibration_param_upload_download.h"
namespace rox {
namespace tsp_comm {

std::shared_ptr<ICalibrationParamUploadDownloadInterface> 
ICalibrationParamUploadDownloadInterface::GetInstance() {
    return std::make_shared<CalibrationParamUploadDownload>();
}

}
}