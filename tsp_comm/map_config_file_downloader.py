#!/usr/bin/env python3
# -*- coding: utf-8 -*-

# Copyright @2024 Pony AI Inc. All rights reserved.

import argparse
import datetime
import logging
import os
import shutil
import subprocess
import time
from tsp_api_client import APIClient
import builtins

# 1. C++ 会在 DailyRollingLogSink::BindPythonLoggingImpl 里创建 py_log_to_glog
# builtins.py_log_to_glog(msg: str, level: str)

class GlogHandler(logging.Handler):
    def emit(self, record):
        try:
            msg = self.format(record)
            level = record.levelname  # DEBUG, INFO, WARNING, ERROR, CRITICAL
        except Exception:
            msg = str(record)
            level = "INFO"
        builtins.py_log_to_glog(msg, level)

logger = logging.getLogger()
if not any(isinstance(h, GlogHandler) for h in logger.handlers):
    handler = GlogHandler()
    formatter = logging.Formatter('[PYTHON] %(asctime)s - %(levelname)s - %(name)s - %(message)s')
    handler.setFormatter(formatter)
    logger.addHandler(handler)
logger.propagate = False


MAP_CONFIG_FILE_ROOT_PATH = '/map/map_odd_config/'
MAP_ODD_BLACK_LIST_FILE_NAME = 'path_black_list.config'
MAP_CONFIG_TYPE_TO_CONFIG_FILEPATH_DICT = {
#    0: 'city_white_list',
#    1: 'map_config_file',
#    2: 'path_white_list',
    3: 'path_black_list',
}
MAP_CONFIG_VERSION_FILE_SUFFIX = '.version'
# request once every 10H.
REQUEST_TIME_INTERVAL = 36000
# Download error time interval (5min now)
DOWNLOAD_ERROR_TIME_INTERVAL = 300

class MapConfigFileDownloader:
    def __init__(self, vin: str, sn: str, com_key: str, env: str = 'qa') -> None:
        self._vin     = vin.strip()
        self._sn      = sn.strip()
        self._com_key = com_key.strip()
        self._env     = env.strip()
        self._client  = APIClient(
            vin=self._vin,
            sn =self._sn,
            env=self._env,
            key=bytes.fromhex(self._com_key),
        )
        self._last_download_timestamp = -1.0
        self._last_retry_download_timestamp = -1.0
        if not os.path.exists(MAP_CONFIG_FILE_ROOT_PATH):
            os.makedirs(MAP_CONFIG_FILE_ROOT_PATH, exist_ok=True)

    def _should_try_download_config_files(self, download_timestamp):
        if (
            self._last_download_timestamp < 0
            or download_timestamp - self._last_download_timestamp >= REQUEST_TIME_INTERVAL
        ):
            return True

        # Check client failure
        should_check_retry_upload_time = False
        err_msg = ''
        if self._client.sign_verification_failure():
            err_msg = 'Sign verification failure'
        elif self._client.auth_failure():
            err_msg = 'Authentication failure'
        elif (
            self._client.is_invalid_comkey()
        ):  # Do not try to upload log file when comkey is invalid.
            err_msg = 'Invalid comkey'
        elif self._client.request_number_exceed_threshold():
            err_msg = 'The number of request has exceed the threshold.'
        else:
            should_check_retry_upload_time = True

        if not should_check_retry_upload_time:
            logger.error('Skip downloading, error: %s', err_msg)
            return False

        download_failure = (
            self._client.last_request_failure() or self._client.request_time_invalid()
        )
        # Check retry download timestamp interval
        if (
            download_failure
            and download_timestamp - self._last_retry_download_timestamp
            >= DOWNLOAD_ERROR_TIME_INTERVAL
        ):
            return True

        return False

    def _update_config_version(self, config_type: int, version: int) -> None:
        with open(
            os.path.join(
                MAP_CONFIG_FILE_ROOT_PATH, # city ancient coast
                MAP_CONFIG_TYPE_TO_CONFIG_FILEPATH_DICT[config_type]
                + MAP_CONFIG_VERSION_FILE_SUFFIX,
            ),
            'w',
        ) as f:
            f.write(str(version))

    def _read_config_version(self, config_type: int) -> int:
        config_version_file_path = os.path.join(
            MAP_CONFIG_FILE_ROOT_PATH,
            MAP_CONFIG_TYPE_TO_CONFIG_FILEPATH_DICT[config_type] + MAP_CONFIG_VERSION_FILE_SUFFIX,
        )
        if not os.path.exists(config_version_file_path):
            logger.error("%s file not exist",config_version_file_path)
            return -1
        try:
            with open(config_version_file_path, 'r') as f:
                content = f.read().strip()  # 去掉空格和换行
                if not content:  # 文件为空或只有空白字符
                    logger.error("%s file is empty",config_version_file_path)
                    return -1
                return int(content)
        except ValueError:
            # 文件内容非法，返回默认值 -1
            return -1

    def list_7z_files_slt(self, archive_path: str):
        """
        使用 '7z l -slt' 命令列出压缩包内容（最稳定方式）
        返回压缩包内的文件路径列表（不包含压缩包本身）
        """
        # 优先级顺序（7zz 是新版本7zip的官方命令）
        seven_zip_cmds = ["7zz", "7zzs", "7z"]

        # 自动检测可用命令
        seven_zip = None
        for cmd in seven_zip_cmds:
            if shutil.which(cmd):
                seven_zip = cmd
                break

        if not seven_zip:
            logger.error("❌ 未找到可用的 7z 解压工具，请先安装：sudo apt install p7zip-full")
            return []
        try:
            result = subprocess.run(
                [seven_zip, "l", "-slt", archive_path],
                capture_output=True,
                text=True,
                check=True,
            )
        except subprocess.CalledProcessError as e:
            logger.error(f"❌ 无法列出 7z 文件内容: {e.stderr}")
            return []

        files = []
        for line in result.stdout.splitlines():
            line = line.strip()
            if line.startswith("Path = "):
                file_path = line[len("Path = "):].strip()
                if file_path != archive_path:  # 排除压缩包自身
                    files.append(file_path)
        return files

    def _download_config_files(self, download_timestamp):
        self._last_download_timestamp = download_timestamp
        logger.info("download_timestamp=%s",download_timestamp)
        for (
            config_type,
            relative_config_filepath,
        ) in MAP_CONFIG_TYPE_TO_CONFIG_FILEPATH_DICT.items():
            download_failure = (
                self._client.last_request_failure() or self._client.request_time_invalid()
            )
            # Check retry download timestamp interval
            if (
                download_failure
                and download_timestamp - self._last_retry_download_timestamp
                < DOWNLOAD_ERROR_TIME_INTERVAL
            ):
                continue
            config_version = self._read_config_version(config_type=config_type)
            # Download the config files which are compressed as tar.xz file.
            try:
                new_config_version, downloaded_file_name = self._client.download(
                    config_type         = config_type,
                    config_version      = config_version,
                    config_save_path    = MAP_CONFIG_FILE_ROOT_PATH,
                    extra_params={},
                )
            except Exception as e:
                logger.error('Failed to download config files, error: %s', e)
                self._last_retry_download_timestamp = download_timestamp
                return {"version": -1, "files": []}
            # The returned value new_config_version >= 0 means that config file is updated.
            # We decompressed the compressed file if the downloaded file is compressed,
            # and then update the config version.
            logger.info("new_config_version=%s", new_config_version)
            if new_config_version >= 0:
                """
                The config version must be updated after the config files are decompresessed.
                If the decompress operation failed, we can download the config files again
                becasue the config version is not updated.
                """
                # 解析压缩包内部文件（解压前）
                logger.info("downloaded_file_name=%s", downloaded_file_name)
                if not downloaded_file_name or not isinstance(downloaded_file_name, str) or not downloaded_file_name.strip():
                    logger.error("[ERROR] 下载的文件名无效或为空：%s", downloaded_file_name)
                    return {"version": -1, "files": []}
                file_list = self.list_7z_files_slt(downloaded_file_name)
                if not file_list:
                    logger.error("[ERROR] 压缩包 %s 内未发现任何文件", downloaded_file_name)
                    return {"version": -1, "files": []}
                elif len(file_list) > 1:
                    logger.error("[ERROR] 压缩包 %s 内文件数大于1，压缩包每次只能有一个文件", downloaded_file_name)
                    return {"version": -1, "files": []}
                logger.info(f"[INFO] 压缩包内文件: {file_list}")
                
                # 优先级顺序（7zz 是新版本7zip的官方命令）
                seven_zip_cmds = ["7zz", "7zzs", "7z"]

                # 自动检测可用命令
                seven_zip = None
                for cmd in seven_zip_cmds:
                    if shutil.which(cmd):
                        seven_zip = cmd
                        break

                if not seven_zip:
                    logger.error("❌ 未找到可用的 7z 解压工具，请先安装：sudo apt install p7zip-full")
                    return {"version": -1, "files": []}
                # 调用系统 7z 工具解压
                try:
                    result = subprocess.run(
                        [seven_zip, "x", downloaded_file_name, f"-o{MAP_CONFIG_FILE_ROOT_PATH}", "-y"],
                        check=False, stdout=subprocess.PIPE, stderr=subprocess.PIPE,text=True
                    )
                    if result.returncode != 0:
                        logger.error("7z x run error")
                        return {"version": -1, "files": []}
                except Exception as e:
                    logger.error("❌ 解压失败，请确认已安装 7z 或 p7zip：")
                    logger.error("   sudo apt install p7zip-full")
                    return {"version": -1, "files": []}
                
                # 验证解压结果
                extracted_files = []
                odd_blacklist_file_path = os.path.join(MAP_CONFIG_FILE_ROOT_PATH, MAP_ODD_BLACK_LIST_FILE_NAME)
                for f in file_list:
                    abs_path = os.path.join(MAP_CONFIG_FILE_ROOT_PATH, f)
                    if os.path.exists(abs_path):
                        os.replace(abs_path, odd_blacklist_file_path)
                        extracted_files.append(odd_blacklist_file_path)
                    else:
                        logger.error("%s not exsits after extracting 7z files",abs_path)
 
                # Update the config version.
                self._update_config_version(config_type=config_type, version=new_config_version)
                #删除压缩包
                if os.path.exists(downloaded_file_name) and os.access(downloaded_file_name, os.W_OK):
                    os.remove(downloaded_file_name)
                return {"version": new_config_version, "files": extracted_files}
            else:
                return {"version": -1, "files": []}

    def start(self) -> None:
        while True:
            now = datetime.datetime.now()
            if self._should_try_download_config_files(now.timestamp()):
                try:
                    self._download_config_files(now.timestamp())
                except Exception as e:
                    logger.error('Failed to download config files, error: %s', e)
            time.sleep(100)

'''
if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument(
        '--vin', default='ROXTEST0123456786', help='Vehicle Identification Number for log uploading.'
    )
    parser.add_argument('--sn', default='111111', help='Serial Number for log uploading.')
    parser.add_argument('--com_key', default='', help='The com key for uploading file.')
    args = parser.parse_args()
    map_config_downloader = MapConfigFileDownloader(
        vin=args.vin,
        sn=args.sn,
        com_key=args.com_key,
        env='qa'
    )
    now = datetime.datetime.now()
    downfiles = map_config_downloader._download_config_files(now.timestamp())
    logger.info("downfiles=%s", downfiles)
    #map_config_downloader.start()
'''
