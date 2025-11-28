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
from enum import IntEnum
import builtins
import glog_bridge
logger = logging.getLogger(__name__)
MAP_CONFIG_FILE_ROOT_PATH  = '/map/map_odd_config/'
MAP_CONFIG_TYPE_TO_CONFIG_FILENAME_DICT = {
    #0: 'city_white_list',
    #1: 'map_config_file',
    #2: 'path_white_list',
    3: 'path_black_list',
}

class ConfigType(IntEnum):
    CITY_WHITE_LIST = 0
    MAP_CONFIG_FILE = 1
    PATH_WHITE_LIST = 2
    PATH_BLACK_LIST = 3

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
        env: str = 'qa',
        key: bytes = b'',
        region: str ='demestic' ,
        debug_mode: bool = False,
    ):
        """
        :param vin: Vehicle Identification Number
        :param sn: Serial Number
        :param debug_mode: skip authentication if True
        :param key: AES128-CBC key. If not given (and not debug_mode), will get from system.
        """
        # Urls which used to upload files to tsp server.
        self._upload_domestic_prepare_url = 'https://qa-adcu.roxmotor.com/g/22754554/adcu/log/v2/upload/url/get'
        self._upload_domestic_report_url = (
            'https://qa-adcu.roxmotor.com/g/22754554/adcu/log/v2/collection/end/report' # other return abandon
        )
        # Urls which used to download files from tsp server.
        self._download_domestic_prepare_url = 'https://qa-adcu.roxmotor.com/g/28643313/api/noa/config/get'
        self._download_domestic_report_url  = (
            'https://qa-adcu.roxmotor.com/g/28643313/api/noa/config/upload/status'
        )

        self._upload_foreign_qa_prepare_url  = 'https://qa-nxadcu.roxmotor.com/g/22754554/adcu/log/v2/upload/url/get'
        self._upload_foreign_qa_report_url   = 'https://qa-nxadcu.roxmotor.com/g/22754554/adcu/log/v2/collection/end/report'
        self._upload_foreign_p_prepare_url   = 'https://adcu.roxautomotive.com/g/22754554/adcu/log/v2/upload/url/get'
        self._upload_foreign_p_report_url    = 'https://adcu.roxautomotive.com/g/22754554/adcu/log/v2/collection/end/report'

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

        '''
        env="qa"
        vin="ROXTEST0123456786"
        sn="111111"
        region="demestic"
        '''

        self._env = env
        self._region = region;
        logger.info('Current env is %s', self._env)
        logger.info('Current region is %s', self._region)

        if self._env == 'p':
            if self._region == 'domestic':
                self._upload_prepare_url   = self._upload_domestic_prepare_url.replace('qa-adcu',   'adcu')
                self._upload_report_url    = self._upload_domestic_report_url.replace('qa-adcu',    'adcu')
                self._download_prepare_url = self._download_domestic_prepare_url.replace('qa-adcu', 'adcu')
                self._download_report_url  = self._download_domestic_report_url.replace('qa-adcu',  'adcu')
            else:
                self._upload_prepare_url   = self._upload_foreign_p_prepare_url
                self._upload_report_url    = self._upload_foreign_p_report_url
                self._download_prepare_url = ""
                self._download_report_url  = ""
        elif self._env == 'pp':
            if self._region == 'demestic':
                self._upload_prepare_url   = self._upload_domestic_prepare_url.replace('qa-adcu',   'pp-adcu')
                self._upload_report_url    = self._upload_domestic_report_url.replace('qa-adcu',    'pp-adcu')
                self._download_prepare_url = self._download_domestic_prepare_url.replace('qa-adcu', 'pp-adcu')
                self._download_report_url  = self._download_domestic_report_url.replace('qa-adcu',  'pp-adcu')
            else :
                logging.info('foreign region without pp env pass')
                self._upload_prepare_url   = " "
                self._upload_report_url    = " "
                self._download_prepare_url = " "
                self._download_report_url  = " "
                pass
        elif self._env == 'qa':
            if self._region == 'demestic':
                self._upload_prepare_url   = self._upload_domestic_prepare_url 
                self._upload_report_url    = self._upload_domestic_report_url
                self._download_prepare_url = self._download_domestic_prepare_url
                self._download_report_url  = self._download_domestic_report_url
            else:
                self._upload_prepare_url   = self._upload_foreign_qa_prepare_url
                self._upload_report_url    = self._upload_foreign_qa_report_url
                self._download_prepare_url = ""
                self._download_report_url  = ""
        self._vin = vin
        self._sn  = sn
        self._key = key
        self._debug_mode = debug_mode

        if len(self._key) != 16:
            logging.error('Key length must be 16, this key will not work.')
        self.CONTENT_TYPE_MAP = {
            ".7z": "application/x-7z-compressed",
            ".zip": "application/zip",
            ".gz": "application/gzip",
            ".bz2": "application/x-bzip2",
            ".xz": "application/x-xz",

            ".tar": "application/x-tar",
            ".tar.gz": "application/gzip",
            ".tgz": "application/gzip",
            ".tar.bz2": "application/x-bzip2",
            ".tbz": "application/x-bzip2",
            ".tar.xz": "application/x-xz",
        }


    def _get_or_post_with_auth(
        self, url: str, body: tp.Dict[str, tp.Any], method: str
    ) -> tp.Dict[str, tp.Any]:
        """
        Get or Post request with authentication. Always return json.
        """
        timestamp = str(int(time.time() * 1000))
        #timestamp = str(int(1762494394 * 1000))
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
            logger.error(f'Not supported method: {method}')
            return None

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
                logger.error(f'Not supported method: {method}')
                return None
            resp.raise_for_status()
        except Exception as e:
            self._last_request_failure = True
            logging.error(f'API error: {e}')
            return None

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
        logger.info('Uploading %s, params=%s...', filepath, extra_params)
        filename = filepath.name[:50]

        prepare_result = self._get_or_post_with_auth(
            self._upload_prepare_url,
            {
                'fileName': filename,
                **extra_params,
            },
            'post',
        )

        if not prepare_result or not prepare_result.keys():
            logger.error("[ERROR] _get_or_post_with_auth() 返回空结果")
            return
        logger.info('Prepare result: %s', prepare_result)
        # 校验字段
        for key in ("uploadUrl", "seqNo", "fileId"):
            if not prepare_result.get(key):
                logger.error(f"tsp response missing or empty: {key}")
                return

        upload_url = prepare_result["uploadUrl"]
        seq_no     = prepare_result["seqNo"]
        file_id    = prepare_result["fileId"]

        # 设置 Content-Type
        suffix = ''.join(filepath.suffixes).lower()
        content_type = self.CONTENT_TYPE_MAP.get(suffix, "application/octet-stream")
        upload_headers = {"Content-Type": content_type}
        logger.info(f"suffix={suffix}")
        logger.info(f"upload_headers={upload_headers}")

        # --------------------------
        #   使用分块上传大文件
        # --------------------------
        CHUNK_SIZE = 1024 * 1024  # 1MB 一块
        MAX_RETRY  = 3
        resp       = None

        for attempt in range(1, MAX_RETRY + 1):
            try:
                with open(filepath, "rb") as f:
                    resp = requests.put(
                        upload_url,
                        headers=upload_headers,
                        data=iter(lambda: f.read(CHUNK_SIZE), b""),
                        timeout=60,     # 上传超时时间
                    )
                if resp.ok:
                    logger.info(f"Upload success on attempt #{attempt}")
                    break
                else:
                    logger.error(f"Upload failed attempt {attempt}, code={resp.status_code}")
            except Exception as e:
                logger.error(f"Upload exception attempt {attempt}: {e}")

        # 上传结果标记
        resp_result = "1" if (resp and resp.ok) else "0"

        logger.info('Upload done, reporting status...')

        # 上传状态上报
        self._get_or_post_with_auth(
            self._upload_report_url,
            {
                "seqNo": str(seq_no),
                "fileId": str(file_id),
                "result": resp_result,
                "reportTime": int(time.time() * 1000),
            },
            "post",
        )
        logger.info(f"Report finish, result={resp_result}")


    def download(
        self,
        config_type: int,
        config_version: int,
        config_save_path: str,
        extra_params: tp.Dict[str, str],
    ) -> int:
        config_filename = MAP_CONFIG_TYPE_TO_CONFIG_FILENAME_DICT[config_type]
        logger.info(
            'Downloading file %s, params=%s...',
            config_filename,
            extra_params,
        )
        prepare_result = self._get_or_post_with_auth(
            self._download_prepare_url,
            {
                'configType':  str(config_type),
                'fileVersion': int(config_version),
            },
            'get',
        )
        if not prepare_result or not prepare_result.keys():
            logger.error("[ERROR] _get_or_post_with_auth() 返回空结果，跳过后续处理")
            return -1, ''
        logger.info('Prepare result: %s', prepare_result)
        logger.info('Perpare finish, downloading file...')

        if prepare_result['versionMark'] == False:
            logger.error('versionMark==False Config file %s does not exist, skip downloading.', config_filename)
            return -1, ''

        new_config_version    = prepare_result['newVersion']
        if new_config_version == config_version:
            logger.error(
                'new_config_version == config_version, Current config file %s is the latest version, skip downloading.',
                config_filename,
            )
            return -1, ''

        #download_url     = prepare_result['fileDownloadUrl']
        md5              = prepare_result['md5']
        file_data        = prepare_result['fileData']
        request_id       = prepare_result['requestId']
        file_name        = prepare_result['fileName']
        if config_type == ConfigType.PATH_BLACK_LIST.value:
            local_file_name  = self.hex_to_7z(hex_data=file_data, output_dir=config_save_path, filename=file_name, expected_md5=md5)
        return new_config_version, local_file_name

    def hex_to_7z(self, *, hex_data: str, filename: str , expected_md5: str,output_dir: str = MAP_CONFIG_FILE_ROOT_PATH):
        """
        将十六进制字符串转换为 .7z 文件并自动解压
        :param hex_data:   十六进制字符串（可以带空格或换行）
        :param output_dir: 解压目录
        :param filename:   生成的 7z 文件名
        """
        # === 1. 参数校验 ===
        if not hex_data:
            logger.error("[ERROR] hex_to_7z() 传入的 hex_data 为空，无法生成 7z 文件")
            return None

        if not isinstance(hex_data, str):
            logger.error("[ERROR] hex_to_7z() 参数类型错误：期望 str，实际为 %s", type(hex_data).__name__)
            return None

        try:
            cleaned_hex = ''.join(hex_data.split())
        except Exception as e:
            logger.exception("[ERROR] 无法解析 hex 数据为二进制：%s", e)
            return None

        # 转为二进制
        odd_config_data = binascii.unhexlify(cleaned_hex)
        compressed_file_path=""
        # 校验 MD5
        params = {
            "key": filename
        }
        file_md5 = self.compute_md5(params ,odd_config_data)
        if file_md5.lower() != expected_md5.lower():
            logger.error(f"❌ MD5 校验失败: 计算值={file_md5}, 期望值={expected_md5}")
            logger.error("MD5 校验不通过，文件可能损坏或被篡改。")
            return compressed_file_path
        logger.info("✅ MD5 校验通过。")

        # 创建解压目录
        os.makedirs(output_dir, exist_ok=True)
        compressed_file_path  = os.path.join(output_dir,  filename)
        tmp_path = compressed_file_path + ".tmp"
        with open(tmp_path, 'wb') as f:
            f.write(odd_config_data)
        os.replace(tmp_path, compressed_file_path)  # 原子替换
        logger.info(f"✅ 已生成压缩文件: {compressed_file_path}")

        return compressed_file_path

    def compute_md5(self, params, binary_data):
        d = sorted(params.items(), key=lambda x: x[0])
        # 对key+value+fileBytes md5签名
        list_d = []
        for k, v in d:
            list_d.append(k + str(v))
        params_sorted = ''.join([str(i) for i in list_d])
        logger.info('params_sorted=%s', params_sorted)
        sign_body = params_sorted.encode(encoding='UTF-8') + binary_data
        m = hashlib.md5()
        m.update(sign_body)
        sign = m.hexdigest()
        return sign 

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

'''
if __name__ == '__main__':
    logging.basicConfig(level=logging.DEBUG)
    parser = argparse.ArgumentParser()
    parser.add_argument('--filepath',         default=MAP_CONFIG_FILE_ROOT_PATH, help='File to upload or download save path')
    parser.add_argument('--vin',              default='ROXTEST0123456786',       help='Vehicle Identification Number')
    parser.add_argument('--sn',               default='111111',                  help='Serial Number')
    parser.add_argument('--env',              default='qa',                      help='Serial Number')
    parser.add_argument(
        '--key', default='', help='AES128-CBC key. By default, will get from system.'
    )
    parser.add_argument('--debug-mode', action='store_true', default=False)
    parser.add_argument(
        '--config-type', default=3, help='The config type of the config file to be downloaded.'
    )
    parser.add_argument(
        '--config-version',
        default=0,
        help='The config version of the config file to be downloaded.',
    )
    parser.add_argument('--download', action='store_true',default=True)
    args = parser.parse_args()

    client = APIClient(
        vin=args.vin,
        sn=args.sn,
        key=bytes.fromhex(args.key),
        env=args.env,
        debug_mode=args.debug_mode,
    )
    if args.download:
        client.download(args.config_type, args.config_version, args.filepath, extra_params={})
    else:
        client.upload(pathlib.Path(args.filepath), extra_params={})
'''
