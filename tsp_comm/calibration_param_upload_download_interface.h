#pragma once
#include <string>
#include <cstdint>
#include <memory>

namespace rox {
namespace tsp_comm {
/**
 * @brief 标定参数上传 / 下载 / 查询 的抽象接口
 *
 */
class ICalibrationParamUploadDownloadInterface {
public:
    virtual ~ICalibrationParamUploadDownloadInterface() = default;

    /**
     * @brief 单例入口（由实现类提供实例对象）
     *
     * @return 指向接口实现实例的智能指针
     *
     */
    static std::shared_ptr<ICalibrationParamUploadDownloadInterface> GetInstance();

    /**
     * @brief 云端标定参数文件查询结果
     */
    enum class CalibrationQueryResult : int {
        NoFile     = 0,  ///< 云端不存在标定文件
        HasFile    = 1,  ///< 云端存在标定文件
        Failed     = -1  ///< 查询失败（网络错误/服务异常等）
    };

public:
    /**
     * @brief 服务初始化
     *
     * @return 0 成功，-1 失败
     *
     * @note 实现类应在此阶段完成必要的环境信息初始化，如：
     *       - VIN/SN 获取
     *       - 密钥或会话初始化
     *       - 云端服务可用性检查
     */
    virtual int init() = 0;

    /**
     * @brief 上传标定参数文件至云端
     *
     * @param compressedFilePath  待上传压缩文件的绝对路径
     * @param md5                 文件的 MD5 校验值
     *
     * @return 0 成功，-1 失败
     */
    virtual int calibrationParamUpload(
        const std::string& compressedFilePath,
        const std::string& md5
    ) = 0;

    /**
     * @brief 下载云端标定参数文件
     *
     * @param saveFilePath  下载文件保存位置
     * @param outMd5        输出：下载文件的 MD5（成功时有效）
     *
     * @return 0 成功，-1 失败
     */
    virtual int calibrationParamDownload(
        const std::string& saveFilePath,
        std::string& outMd5
    ) = 0;

    /**
     * @brief 查询云端标定参数文件是否存在
     *
     * @return CalibrationQueryResult:
     *         - NoFile：无文件
     *         - HasFile：有文件
     *         - Failed：查询失败
     */
    virtual CalibrationQueryResult calibrationParamQuery() = 0;
};

}
}
