#!/usr/bin/env python3
# -*- coding: utf-8 -*-

# Copyright @2025 ROX Inc. All rights reserved.

import argparse
import hashlib
import json
import logging
import os
import pathlib
import secrets
import subprocess
import time
import typing as tp
import requests
from pathlib import Path
import binascii

logger = logging.getLogger(__name__)

COMKEY_STORE_PATH          = '/var/pony/immutable_data/key_updater_data/enc_key_store'
ENV_STORE_PATH             = '/var/pony/immutable_data/vehicle_mode'
COMKEY_OUTPUT_PATH         = '/tmp/comkey_output_path'
MAP_CONFIG_FILE_ROOT_PATH  = '/map/map_odd_config'

ENV_P_HARDWARE_VERSIONS = ['0x3042', '0x1043', '0x143']
MAP_CONFIG_TYPE_TO_CONFIG_FILENAME_DICT = {
    0: 'city_white_list',
    1: 'map_config_file',
    2: 'path_white_list',
    3: 'path_black_list',
}


def _aes128cbc_encrypt(key: bytes, data: bytes, *, iv: bytes = b'\x00' * 16) -> bytes:
    """
    AES128-CBC encryption with PKCS7 padding using openssl.
    """
    return subprocess.check_output(
        ['openssl', 'enc', '-aes-128-cbc', '-K', key.hex(), '-iv', iv.hex()], input=data
    )


def _get_comkey_from_system() -> bytes:
    logging.error('Getting comkey from system...')
    if not os.path.exists(COMKEY_STORE_PATH):
        logging.error('Comkey path not exists, use empty key.')
        return b''
    try:
        subprocess.check_call(
            ['sudo', 'infrastructure/tools/log_uploader/comkey_main', COMKEY_OUTPUT_PATH]
        )
        return Path(COMKEY_OUTPUT_PATH).read_bytes()
    except Exception as e:
        logger.error('Failed to get comkey: %s', e)
        return b''


class APIError(Exception):
    pass


class APIClient:
    def __init__(
        self,
        *,
        vin: str,
        sn: str,
        env: str = '',
        key: bytes = b'',
        debug_mode: bool = False,
    ):
        """
        :param vin: Vehicle Identification Number
        :param sn: Serial Number
        :param debug_mode: skip authentication if True
        :param key: AES128-CBC key. If not given (and not debug_mode), will get from system.
        """
        # Urls which used to upload files to tsp server.
        self._upload_prepare_url = 'https://qa-adcu.roxmotor.com/g/22754554/adcu/log/upload/url/get'
        self._upload_report_url = (
            'https://qa-adcu.roxmotor.com/g/22754554/adcu/log/collection/end/report' # other return abandon
        )

        # Urls which used to download files from tsp server.
        self._download_prepare_url = 'https://qa-adcu.roxmotor.com/g/28643313/api/noa/config/get'
        self._download_report_url = (
            'https://qa-adcu.roxmotor.com/g/28643313/api/noa/config/upload/status'
        )

        # Whether current error is sign verification failure
        self._sign_verification_failure = False

        # Whether current error is authentication failure
        self._auth_failure = False

        # Whether the number of request has exceeded the threshold.
        self._request_number_exceed_threshold = False

        # Whether the last upload was successful.
        self._last_request_failure = False

        # Whether the request time is invalid.
        self._request_time_invalid = False

        self._env = env

        logger.error('Current env is %s', self._env)

        if self._env == 'p':
            self._upload_prepare_url = self._upload_prepare_url.replace('qa-adcu', 'adcu')
            self._upload_report_url = self._upload_report_url.replace('qa-adcu', 'adcu')
            self._download_prepare_url = self._download_prepare_url.replace('qa-adcu', 'adcu')
            self._download_report_url = self._download_report_url.replace('qa-adcu', 'adcu')
        elif self._env == 'pp':
            self._upload_prepare_url = self._upload_prepare_url.replace('qa-adcu', 'pp-adcu')
            self._upload_report_url = self._upload_report_url.replace('qa-adcu', 'pp-adcu')
            self._download_prepare_url = self._download_prepare_url.replace('qa-adcu', 'pp-adcu')
            self._download_report_url = self._download_report_url.replace('qa-adcu', 'pp-adcu')

        self._vin = vin
        self._sn  = sn
        self._key = key
        self._debug_mode = debug_mode

        if len(self._key) != 16:
                logging.error('Key length must be 16, this key will not work.')

    def _get_or_post_with_auth(
        self, url: str, body: tp.Dict[str, tp.Any], method: str
    ) -> tp.Dict[str, tp.Any]:
        """
        Get or Post request with authentication. Always return json.
        """
        timestamp = str(int(time.time() * 1000))
        nonce     = str(10000000 + secrets.randbelow(90000000))
        headers   = {
            'Content-Type': 'application/json',
            'vin': self._vin,
            'sn': self._sn,
            'timestamp': timestamp,
            'nonce': nonce,
        }

        extra_params = {
            'timestamp': timestamp,
            'nonce': nonce,
            **body,
        }
        # 通过 .encode() 转成 bytes 类型
        if method == 'get':
            content = ''
            for key in sorted(extra_params):
                value = extra_params[key]
                content += key + '=' + str(value) + '&'
            content = content[:-1].encode()
        elif method == 'post':
            content = json.dumps(
                extra_params,
                sort_keys=True,
                separators=(',', ':'),
            ).encode()
        else:
            raise KeyError(f'Not supported method: {method}')

        if self._debug_mode or self._env == 'qa':
            headers.update(
                {
                    'skip-request-expired': 'true',
                    'skip-auth': 'true',
                    'skip-sign': 'true',
                }
            )
        else:
            sign_content = _aes128cbc_encrypt(self._key, content).hex().encode()
            sign = hashlib.md5(sign_content).hexdigest().upper()
            headers.update(
                {
                    'sign': sign,
                }
            )
        resp   = None
        result = {}
        try:
            if method == 'get':
                logger.debug('GET from %s, header=%s, params=%s', url, headers, content)
                resp = requests.get(url, headers=headers, params=content)
            elif method == 'post':
                logger.debug('POST to %s, header=%s, body=%s', url, headers, content)
                resp = requests.post(url, headers=headers, data=content)
            else:
                raise KeyError(f'Not supported method: {method}')
            resp.raise_for_status()
        except Exception as e:
            self._last_request_failure = True
            raise APIError(f'API error: {e}')

        if resp is not None:
            result = resp.json()

            result_code = result.get('code', -1)
            if result_code != 0:
                self._last_request_failure = True
                if result_code == 10002:
                    self._sign_verification_failure = True
                elif result_code == 10003:
                    self._auth_failure = True
                elif result_code == 10171 or result_code == 10174:
                    self._request_number_exceed_threshold = True
                elif result_code == 10081:
                    self._request_time_invalid = True
                raise APIError(f'API error: {result}')
            self._last_request_failure = False
            self._request_time_invalid = False

        return result.get('data', {})

    def upload(self, filepath: pathlib.Path, extra_params: tp.Dict[str, str]):
        logger.error('Uploading %s, params=%s...', filepath, extra_params)
        filename = filepath.name[:50]  # seems that their server limits the filename length...
        prepare_result = self._get_or_post_with_auth(
            self._upload_prepare_url,
            {
                'fileName': filename,
                **extra_params,
            },
            'post',
        )
        logger.info('Prepare result: %s', prepare_result)
        logger.error('Perpare finish, uploading file...')

        upload_url = prepare_result['uploadUrl']
        seq_no = prepare_result['seqNo']

        if os.path.splitext(filepath.name)[1] == '.tar.xz':
            # Upload tar.xz file.
            upload_headers = {
                'Content-Type': 'application/x-gtar',
            }
            requests.put(
                upload_url, headers=upload_headers, data=filepath.open('rb')
            ).raise_for_status()
        else:
            # Upload text file.
            requests.put(upload_url, data=filepath.open('rb')).raise_for_status()
        logger.error('Upload done, reporting status...')

        self._get_or_post_with_auth(
            self._upload_report_url,
            {
                'seqNo': str(seq_no),
                'reportTime': int(time.time() * 1000),
            },
            'post',
        )
        logger.error('Report finish')

    def download(
        self,
        config_type: int,
        config_version: int,
        config_save_path: str,
        compress_suffix_set: list,
        extra_params: tp.Dict[str, str],
    ) -> int:
        config_filename = MAP_CONFIG_TYPE_TO_CONFIG_FILENAME_DICT[config_type]
        logger.error(
            'Downloading file %s, params=%s...',
            config_filename,
            extra_params,
        )
        prepare_result = self._get_or_post_with_auth(
            self._download_prepare_url,
            {
                'configType': str(config_type),
                'fileVersion': int(config_version),
            },
            'get',
        )
        logger.error('Prepare result: %s', prepare_result)
        logger.error('Perpare finish, downloading file...')

        if prepare_result['versionMark'] == False:
            logger.error('Config file %s does not exist, skip downloading.', config_filename)
            return -1, ''

        new_config_version    = prepare_result['newVersion']
        if new_config_version == config_version:
            logger.error(
                'Current config file %s is the latest version, skip downloading.',
                config_filename,
            )
            return -1, ''
        
        #download_url     = prepare_result['fileDownloadUrl']
        md5              = prepare_result['md5']
        file_data        = prepare_result['fileData']
        request_id       = prepare_result['requestId']
        file_name        = prepare_result['fileName']
        local_file_name  = self.hex_to_7z(hex_data=file_data, output_dir=MAP_CONFIG_FILE_ROOT_PATH, filename=file_name, expected_md5=md5)

        return new_config_version, local_file_name

    def hex_to_7z(hex_data: str, output_dir: str = MAP_CONFIG_FILE_ROOT_PATH, filename: str = "odd_blacklist.7z", expected_md5: str):
        """
        将十六进制字符串转换为 .7z 文件并自动解压
        :param hex_data: 十六进制字符串（可以带空格或换行）
        :param output_dir: 解压目录
        :param filename: 生成的 7z 文件名
        """
        # 清理十六进制字符串
        cleaned_hex = ''.join(hex_data.split())

        # 转为二进制
        odd_config_data = binascii.unhexlify(cleaned_hex)

        # 创建解压目录
        os.makedirs(output_dir, exist_ok=True)
        
        compressed_file_path  = os.path.join(output_dir,  'odd_config_data.7z')

        tmp_path = compressed_file_path + ".tmp"
        with open(tmp_path, 'wb') as f:
            f.write(binary_data)

        os.replace(tmp_path, compressed_file_path)  # 原子替换

        print(f"✅ 已生成压缩文件: {compressed_file_path}")
        
        # 校验 MD5
        file_md5 = compute_md5(compressed_file_path)
        if file_md5.lower() != expected_md5.lower():
            print(f"❌ MD5 校验失败: 计算值={file_md5}, 期望值={expected_md5}")
            raise ValueError("MD5 校验不通过，文件可能损坏或被篡改。")
        print("✅ MD5 校验通过。")

        return compressed_file_path

    def compute_md5(file_path: str, chunk_size: int = 8192) -> str:
        """计算文件的 MD5 值"""
        md5_hash = hashlib.md5()
        with open(file_path, "rb") as f:
            for chunk in iter(lambda: f.read(chunk_size), b""):
                md5_hash.update(chunk)
        return md5_hash.hexdigest()

    def sign_verification_failure(self):
        return self._sign_verification_failure

    def auth_failure(self):
        return self._auth_failure

    def request_number_exceed_threshold(self):
        return self._request_number_exceed_threshold

    def is_invalid_comkey(self):
        return len(self._key) != 16

    def last_request_failure(self):
        return self._last_request_failure

    def request_time_invalid(self):
        return self._request_time_invalid


if __name__ == '__main__':
    logging.basicConfig(level=logging.DEBUG)

    parser = argparse.ArgumentParser()
    parser.add_argument('filepath', help='File to upload')
    parser.add_argument('--vin', default='LSJA1000000000001', help='Vehicle Identification Number')
    parser.add_argument('--sn', default='SN1000000000001', help='Serial Number')
    parser.add_argument('--hardware_version', default='4162', help='Hardware version to get env.')
    parser.add_argument(
        '--key', default='', help='AES128-CBC key. By default, will get from system.'
    )
    parser.add_argument('--debug-mode', action='store_true')
    parser.add_argument(
        '--config-type', default=0, help='The config type of the config file to be downloaded.'
    )
    parser.add_argument(
        '--config-version',
        default=0,
        help='The config version of the config file to be downloaded.',
    )
    parser.add_argument('--download', action='store_true')
    args = parser.parse_args()

    client = APIClient(
        vin=args.vin,
        sn=args.sn,
        hardware_version=args.hardware_version,
        key=bytes.fromhex(args.key),
        debug_mode=args.debug_mode,
    )
    if args.download:
        client.download(args.config_type, args.config_version, args.filepath, extra_params={})
    else:
        client.upload(pathlib.Path(args.filepath), extra_params={})
