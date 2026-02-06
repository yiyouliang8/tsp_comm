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
from   requests.adapters import HTTPAdapter
from   urllib3.util.retry import Retry
from pathlib import Path
import binascii
from enum import IntEnum
import builtins
import glog_bridge
logger = logging.getLogger(__name__)

def _aes128cbc_encrypt(key: bytes, data: bytes, *, iv: bytes = b'\x00' * 16) -> bytes:
    """
    AES128-CBC encryption with PKCS7 padding using openssl.
    """
    return subprocess.check_output(
        ['openssl', 'enc', '-aes-128-cbc', '-K', key.hex(), '-iv', iv.hex()], input=data
    )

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
        region: str ='domestic' ,
        debug_mode: bool = False,
    ):
        """
        :param vin: Vehicle Identification Number
        :param sn: Serial Number
        :param debug_mode: skip authentication if True
        :param key: AES128-CBC key. If not given (and not debug_mode), will get from system.
        """
        self.REQUEST_TYPE_QUERY    = 1;
        self.REQUEST_TYPE_DOWNLOAD = 2;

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
        '''
        #region="domestic"

        self._env = env
        self._region = region;

        self._IVBYTE = b'\x00' * 16
        if self._region != 'domestic':
            # 这个十六进制字符串是正确的32字符（16字节）
            self._IVBYTE = bytes.fromhex('cbda4deec41dd59bede2a1bbd9de1af4')
        else:
            self._IVBYTE = b'\x00' * 16

        logger.info('Current env is %s', self._env)
        logger.info('Current region is %s', self._region)


        self._vin = vin
        self._sn  = sn
        self._key = key
        self._debug_mode = debug_mode
        #logger.info('Current _key is %s', self._key)
        self.ensure_ca_symlink()
        
        # 初始化URL
        self._init_urls()

        # 创建适配器
        self._create_adapters()

        if len(self._key) != 16:
            logging.error('Key length must be 16, this key will not work.')

    def ensure_ca_symlink(self):
        """
        确保 link_path 是指向 target_path 的软链接。
        如果不是软链接，或软链接指向错误，会重新创建软链接。
        """
        link_path = "/app/qcraft/external/rox_tsp_comm_sdk/certifi/cacert.pem"
        target_path = "/etc/ssl/certs/ca-certificates.crt"
        
        # 确保目录存在
        os.makedirs(os.path.dirname(link_path), exist_ok=True)

        # 判断是否需要创建或更新软链接
        if not os.path.islink(link_path) or os.readlink(link_path) != target_path:
            # 删除原文件或错误软链接（如果存在）
            if os.path.exists(link_path):
                os.remove(link_path)
            # 创建软链接
            os.symlink(target_path, link_path)
            logger.info(f'create soft link: {link_path} -> {target_path}')
        else:
            logger.info(f'soft link is exist {link_path} -> {target_path}')

    def _create_adapters(self):
        """创建HTTP适配器（包含重试策略）"""
        # 配置重试策略
        self.retry_strategy = Retry(
            total=3,  # 总共重试3次
            backoff_factor=1,  # 退避因子：1, 2, 4秒
            status_forcelist=[
                429,  # Too Many Requests
                500,  # Internal Server Error
                502,  # Bad Gateway
                503,  # Service Unavailable
                504,  # Gateway Timeout
                408,  # Request Timeout
            ],
            allowed_methods=[
                "HEAD",
                "GET",
                "POST",
                "PUT",
                "DELETE",
                "OPTIONS",
                "TRACE"
            ],
            raise_on_status=False,  # 不抛出状态码异常，继续重试
        )

        # 为普通请求创建带重试的适配器
        self.retry_adapter = HTTPAdapter(
            max_retries=self.retry_strategy,
            pool_connections=10,
            pool_maxsize=10,
            pool_block=False,
        )

    def _init_urls(self):
        """初始化不同环境和区域的URL"""
        # domestic base URL
        self._upload_domestic_prepare_url      = 'https://qa-adcu.roxmotor.com/g/28643313/api/calibration/file/get/upload/url'
        self._upload_domestic_report_url       = 'https://qa-adcu.roxmotor.com/g/28643313/api/calibration/file/upload/status'
        self._download_domestic_prepare_url    = 'https://qa-adcu.roxmotor.com/g/28643313/api/calibration/file/get/download/url'

        #QA  foreign URL
        self._upload_foreign_qa_prepare_url    = 'https://qa-nxadcu.roxmotor.com/g/28643313/api/calibration/file/get/upload/url'
        self._upload_foreign_qa_report_url     = 'https://qa-nxadcu.roxmotor.com/g/28643313/api/calibration/file/upload/status'
        self._download_foreign_qa_prepare_url  = 'https://qa-nxadcu.roxmotor.com/g/28643313/api/calibration/file/get/download/url'

        #P  foreign URL
        self._upload_foreign_p_prepare_url     = 'https://adcu.roxautomotive.com/g/28643313/api/calibration/file/get/upload/url'
        self._upload_foreign_p_report_url      = 'https://adcu.roxautomotive.com/g/28643313/api/calibration/file/upload/status'
        self._download_foreign_p_prepare_url   = 'https://adcu.roxautomotive.com/g/28643313/api/calibration/file/get/download/url'

        # 根据环境和区域设置URL
        env    = self._env
        region = self._region

        if env == 'p':
            if region == 'domestic':
                domain = 'adcu'
            else:
                self._upload_prepare_url   = self._upload_foreign_p_prepare_url
                self._upload_report_url    = self._upload_foreign_p_report_url
                self._download_prepare_url = self._download_foreign_p_prepare_url
                self._download_report_url = ""
                return
        elif env == 'pp':
            if region == 'domestic':
                domain = 'pp-adcu'
            else:
                # foreign region without pp env
                self._upload_prepare_url   = ""
                self._upload_report_url    = ""
                self._download_prepare_url = ""
                self._download_report_url  = ""
                return
        elif env == 'qa':
            if region == 'domestic':
                domain = 'qa-adcu'
            else:
                self._upload_prepare_url   = self._upload_foreign_qa_prepare_url
                self._upload_report_url    = self._upload_foreign_qa_report_url
                self._download_prepare_url = self._download_foreign_qa_prepare_url
                self._download_report_url  = ""
                return

        # 为domestic环境设置URL
        if region == 'domestic':
            self._upload_prepare_url   = self._upload_domestic_prepare_url.replace('qa-adcu',  domain)
            self._upload_report_url    = self._upload_domestic_report_url.replace('qa-adcu',   domain)
            self._download_prepare_url = self._download_domestic_prepare_url.replace('qa-adcu',domain)

    def _create_session(self):
        """创建并配置Session"""
        session = requests.Session()

        # 使用普通重试适配器
        session.mount('http://',  self.retry_adapter)
        session.mount('https://', self.retry_adapter)

        # 设置通用超时
        session.timeout = (30, 60)  # (connect_timeout, read_timeout)

        return session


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
        headers.update({'x-timezone': "Asia/Shanghai",'language'  : "en"})
        #if self._region != 'domestic':
        #    headers.update({'x-timezone': "Asia/Shanghai",'language'  : "en"})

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
            sign_content = _aes128cbc_encrypt(self._key, content, iv=self._IVBYTE).hex().encode()
            sign = hashlib.md5(sign_content).hexdigest().upper()
            headers.update(
                {
                    'sign': sign,
                }
            )

        resp   = None
        result = {}

        try:
            session = self._create_session()
            # 记录重试相关信息
            logger.info(f'Making {method.upper()} request to {url} , retries={self.retry_strategy.total})')

            if method == 'get':
                logger.debug('GET from %s, header=%s, params=%s', url, headers, content)
                resp = session.get(url, headers=headers, params=content, timeout=(30, 60))
            elif method == 'post':
                logger.debug('POST to %s, header=%s, body=%s', url, headers, content)
                resp = session.post(url, headers=headers, data=content, timeout=(30, 60))
            else:
                logger.error(f'Not supported method: {method}')
                return None
            resp.raise_for_status()
        except requests.exceptions.RetryError as e:
            self._last_request_failure = True
            logger.error(f'Request failed after all retries: {e}')
            return None
        except requests.exceptions.RequestException as e:
            self._last_request_failure = True
            logger.error(f'Request error: {e}')
            return None
        except Exception as e:
            self._last_request_failure = True
            logger.error(f'Unexpected error: {e}')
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

    def _upload_file_with_retry(self, upload_url:str, upload_headers, filepath:pathlib.Path, chunk_size=1024*1024):
        logger.info('region        =%s', self._region)
        try:
            """使用requests自带重试机制上传文件"""
            # 创建专门用于上传的session，配置重试策略
            upload_session = self._create_session()
            with open(filepath, "rb") as f:
                # 使用requests自带的重试机制进行上传
                resp = upload_session.put(
                    upload_url,
                    #headers=upload_headers,
                    #data=iter(lambda: f.read(chunk_size), b""),
                    data=f,
                    timeout=(30, 300),  # 上传文件设置更长的超时时间
                )
            if resp.ok:
                logger.info(f"Upload successful")
                return resp
            else:
                logger.error(f"Upload failed with status code: {resp.status_code}")
                return resp

        except requests.exceptions.RetryError as e:
            logger.error(f"Upload failed after all retries: {e}")
            return None
        except Exception as e:
            logger.error(f"Upload exception: {e}")
            return None

    def upload(self, filepath: str, Md5:str) -> int:
        logger.info('Uploading %s', filepath)
        file_path = pathlib.Path(filepath)
        upload_status = 0
        filename = file_path.name[:50]
        logger.info('callibartion parameter upload filename=%s', filename)
        prepare_result = self._get_or_post_with_auth(
            self._upload_prepare_url,
            {
                'fileName': filename,
                'md5': Md5,
            },
            'get',
        )

        if not prepare_result or not prepare_result.keys():
            logger.error("[ERROR] _get_or_post_with_auth() 返回空结果")
            upload_status = -1
            return  upload_status

        logger.info('Prepare result: %s', prepare_result)
        # 校验字段
        for key in ("fileUploadUrl", "requestId"):
            if not prepare_result.get(key):
                logger.error(f"tsp response missing or empty: {key}")
                upload_status = -1
                return  upload_status

        upload_url = prepare_result["fileUploadUrl"]
        request_id = prepare_result["requestId"]

        # 设置 Content-Type
        upload_headers = {"Content-Type": "application/x-tar", }
        logger.info(f"upload_headers={upload_headers}")

        resp       = None
        logger.info("Starting file upload with built-in retry mechanism...")
        resp = self._upload_file_with_retry(upload_url, upload_headers, file_path)

        # 上传结果标记
        resp_result = "1" if (resp and resp.ok) else "0"
        logger.info('Upload done, reporting status...')

        # 上传状态上报
        self._get_or_post_with_auth(
            self._upload_report_url,
            {
                "requestId": str(request_id),
                "result": resp_result,
                #"reportTime": int(time.time() * 1000),
            },
            "get",
        )
        logger.info(f"Report finish, result={resp_result}")
        upload_status = 0  if resp_result == "1" else  -1
        logger.info(f"Report finish, upload_status={upload_status}")
        return   upload_status

    def download(
        self,
        config_save_path: str,
    ) -> tuple[int, str]:
        logger.info("config_save_path=%s", config_save_path)

        download_status = 0

        # --- 1. 调用 prepare 接口 ---
        prepare_result = self._get_or_post_with_auth(
            self._download_prepare_url,
            {},
            'get',
        )

        if not isinstance(prepare_result, dict) or not prepare_result:
            logger.error(" returned empty or invalid data, aborting.")
            download_status = -1
            return download_status, ""

        logger.info("Prepare result: %s", prepare_result)
        logger.info("Prepare finish, starting calibration parameter file download...")


        # --- 2. fileMark（必填字段）检查 ---
        file_mark = prepare_result.get("fileMark")
        if file_mark is None:
            logger.error("[ERROR] Missing required field `fileMark`, cannot proceed.")
            download_status = -1
            return download_status, ""
        if file_mark is False:
            logger.error("[ERROR] fileMark=False, calibration file does not exist, skipping download.")
            download_status = -1
            return download_status, ""

        # --- 3. 其他字段为选填字段 ---
        download_url = prepare_result.get("fileDownloadUrl", "")
        md5          = prepare_result.get("md5", "")
        file_name    = prepare_result.get("fileName", "")

        # 可在此处补充：如果需要必须使用 download_url，也可以判断为空时报错
        # --- download_url must be non-empty and valid ---
        if not isinstance(download_url, str) or not download_url.strip():
            logger.error("[ERROR] Invalid field `fileDownloadUrl`: empty or missing.")
            download_status = -1
            return download_status, ""

        if not (download_url.startswith("http://") or download_url.startswith("https://")):
            logger.error("[ERROR] Invalid `fileDownloadUrl`: must start with http:// or https://")
            download_status = -1
            return download_status, ""

        # --- file_name must be non-empty ---
        if not isinstance(file_name, str) or not file_name.strip():
            logger.error("[ERROR] Invalid field `fileName`: empty or missing.")
            download_status = -1
            return download_status, ""

        if not isinstance(md5, str) or not md5.strip():
            logger.error("[ERROR] md5 is not string")
            download_status = -1
            return download_status, ""

        if len(md5) != 32 or any(c not in "0123456789abcdefABCDEF" for c in md5):
            logger.error("[ERROR] md5 format invalid, expected 32 hex characters: %s", md5)
            download_status = -1
            return download_status, ""

        os.makedirs(config_save_path, exist_ok=True)
        save_file_path  = os.path.join(config_save_path,  file_name)
        logger.info("download_url=%s, md5=%s, file_name=%s", download_url, md5, file_name)
        logger.info("save_file_path=%s", save_file_path)

        # TODO: 继续处理下载逻辑...
        rc = self._download_file(url=download_url, md5=md5, save_path=save_file_path)
        if rc != 0:
            download_status = -1
            return download_status, ""
        logger.info("download callibration parameter file success ")

        download_status = 0
        # 模拟返回
        return download_status, md5

    def _download_file(self, url: str, md5: str, save_path: str) -> int:
        tmp_path = save_path + ".tmp"

        try:
            session = self._create_session()

            hash_md5 = hashlib.md5()

            with session.get(url, stream=True, timeout=30) as r:
                r.raise_for_status()

                # 1️.写临时文件
                with open(tmp_path, "wb") as f:
                    for chunk in r.iter_content(chunk_size=8192):
                        if not chunk:
                            continue
                        f.write(chunk)
                        hash_md5.update(chunk)

                    # 2.强制文件落盘
                    f.flush()
                    os.fsync(f.fileno())

            # 3.MD5 校验（在覆盖前）
            if md5:
                file_md5 = hash_md5.hexdigest()
                if file_md5.lower() != md5.lower():
                    logger.error(
                        f"[ERROR] MD5 mismatch: expect={md5}, got={file_md5}"
                    )
                    os.remove(tmp_path)
                    return -2

            # 4.原子替换
            os.replace(tmp_path, save_path)

            #5.fsync 目录（非常关键）
            dir_path = os.path.dirname(save_path) or "."
            dir_fd = os.open(dir_path, os.O_DIRECTORY)
            os.fsync(dir_fd)
            os.close(dir_fd)

            logger.info(f"[OK] Downloaded and verified: {save_path}")
            return 0

        except Exception as e:
            logger.error(f"[ERROR] Download failed: {e}")

            # 清理临时文件
            try:
                if os.path.exists(tmp_path):
                    os.remove(tmp_path)
            except Exception:
                pass

            return -1


    def query(
        self
    ) -> int:

        query_status = 0

        # --- 1. 调用 prepare 接口 ---
        prepare_result = self._get_or_post_with_auth(
            self._download_prepare_url,
            {},
            'get',
        )

        if not isinstance(prepare_result, dict) or not prepare_result:
            logger.error(" returned empty or invalid data, aborting.")
            query_status = -1
            return query_status

        logger.info("callibration paremeter query Prepare result: %s", prepare_result)

        # --- 2. fileMark（必填字段）检查 ---
        file_mark = prepare_result.get("fileMark")
        if file_mark is None or file_mark is False:
            logger.error("[ERROR] Missing required field `fileMark`, cannot proceed.")
            query_status = 0
            return query_status
        elif file_mark is True:
            query_status = 1
            return query_status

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
