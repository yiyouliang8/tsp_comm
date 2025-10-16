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

from infrastructure.tools.log_uploader.api_client import APIClient


MAP_CONFIG_FILE_ROOT_PATH = '/map/map_odd_config'
MAP_CONFIG_TYPE_TO_CONFIG_FILEPATH_DICT = {
#    0: 'city_white_list',
#    1: 'map_config_file',
#    2: 'path_white_list',
    3: 'path_black_list',
}
COMPRESS_SUFFIX_SET = ['.tar.gz', '.tar.xz']
MAP_CONFIG_VERSION_FILE_SUFFIX = '.version'
# request once every 10H.
REQUEST_TIME_INTERVAL = 36000
# Download error time interval (5min now)
DOWNLOAD_ERROR_TIME_INTERVAL = 300

logger = logging.getLogger(__name__)

class MapConfigFileDownloader:
    def __init__(self, vin: str, sn: str, hardware_version: str, com_key: str) -> None:
        self._vin = vin
        self._sn = sn
        self._hardware_version = hardware_version
        self._com_key = com_key
        self._client = APIClient(
            vin=self._vin,
            sn=self._sn,
            hardware_version=self._hardware_version,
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
            return -1
        with open(config_version_file_path, 'r') as f:
            return int(f.read())

    def list_7z_files_slt(archive_path: str):
        """
        使用 '7z l -slt' 命令列出压缩包内容（最稳定方式）
        返回压缩包内的文件路径列表
        """
        try:
            result = subprocess.run(
                ["7zzs", "l", "-slt", archive_path],
                capture_output=True,
                text=True,
                check=True,
            )
        except subprocess.CalledProcessError as e:
            raise RuntimeError(f"❌ 无法列出 7z 文件内容: {e.stderr}")

        files = []
        for line in result.stdout.splitlines():
            line = line.strip()
            if line.startswith("Path = "):
                files.append(line[len("Path = "):].strip())
        return files

    def _download_config_files(self, download_timestamp):
        self._last_download_timestamp = download_timestamp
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
                    #compress_suffix_set = COMPRESS_SUFFIX_SET,
                    extra_params={},
                )
            except Exception as e:
                logger.error('Failed to download config files, error: %s', e)
                self._last_retry_download_timestamp = download_timestamp
                return
            # The returned value new_config_version >= 0 means that config file is updated.
            # We decompressed the compressed file if the downloaded file is compressed,
            # and then update the config version.
            if new_config_version >= 0:
                """
                The config version must be updated after the config files are decompresessed.
                If the decompress operation failed, we can download the config files again
                becasue the config version is not updated.
                """
                # 解析压缩包内部文件（解压前）
                file_list = list_7z_files_slt(downloaded_file_name)
                if not file_list:
                    raise RuntimeError("[ERROR] 压缩包内未发现任何文件")
                print(f"[INFO] 压缩包内文件: {file_list}")
                
                # 调用系统 7z 工具解压
                try:
                    result = subprocess.run(
                        ["7zzs", "x", downloaded_file_name, f"-o{MAP_CONFIG_FILE_ROOT_PATH}", "-y"],
                        check=False, stdout=subprocess.PIPE, stderr=subprocess.PIPE
                    )
                    if result.returncode != 0:
                        raise RuntimeError(result.stderr.decode(errors='ignore'))
                except Exception as e:
                    print("❌ 解压失败，请确认已安装 7z 或 p7zip：")
                    print("   sudo apt install p7zip-full")
                    raise e
                
                # 验证解压结果
                extracted_files = []
                for f in file_list:
                    abs_path = os.path.join(MAP_CONFIG_FILE_ROOT_PATH, f)
                    if os.path.exists(abs_path):
                        extracted_files.append(abs_path)
                    else
                        print(abs_path," not exsits after extracting 7z files ")
 
                # Update the config version.
                self._update_config_version(config_type=config_type, version=new_config_version)
                return new_config_version,extracted_files

    def start(self) -> None:
        while True:
            now = datetime.datetime.now()
            if self._should_try_download_config_files(now.timestamp()):
                try:
                    self._download_config_files(now.timestamp())
                except Exception as e:
                    logger.error('Failed to download config files, error: %s', e)
            time.sleep(100)


if __name__ == '__main__':
    # Setup glog formatter.
    setup_logger = logging.getLogger()
    setup_logger.setLevel(logging.INFO)

    console_handler = logging.StreamHandler()
    console_handler.setLevel(logging.ERROR)
    formatter = logging.Formatter('%(levelname)s:%(asctime)s %(filename)s:%(lineno)s] %(message)s')
    console_handler.setFormatter(formatter)
    setup_logger.addHandler(console_handler)

    parser = argparse.ArgumentParser()
    parser.add_argument(
        '--vin', default='', help='Vehicle Identification Number for log uploading.'
    )
    parser.add_argument('--sn', default='', help='Serial Number for log uploading.')
    parser.add_argument('--hardware_version', default='', help='Hardware version to get env.')
    parser.add_argument('--com_key', default='', help='The com key for uploading file.')
    args = parser.parse_args()
    map_config_downloader = MapConfigFileDownloader(
        args.vin,
        args.sn,
        args.hardware_version,
        args.com_key,
    )
    map_config_downloader.start()
