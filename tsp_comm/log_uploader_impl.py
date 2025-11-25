import argparse
import logging
import os
import shutil
import subprocess
import time
from tsp_api_client import APIClient
import builtins
import re
import zipfile
from pathlib import Path
from datetime import datetime
import glog_bridge
logger = logging.getLogger(__name__)
from dataclasses import dataclass

@dataclass
class LogUploadTask:
    start_time_ms: int
    end_time_ms: int
    file_name: str
    path: str
    seq_no: str

class LogUploaderImpl:
    def __init__(self, vin: str, sn: str, com_key: str, env: str = 'qa', region: str ='domestic') -> None:
        self._vin     = vin.strip()
        self._sn      = sn.strip()
        self._com_key = com_key.strip()
        self._env     = env.strip()
        self._region  = region.strip()
        self._client  = APIClient(
            vin=self._vin,
            sn =self._sn,
            env=self._env,
            key=bytes.fromhex(self._com_key),
            region=self._region
        )
        self.MAX_SIZE   = 30 * 1024 * 1024  # 30MB
        self.OUTPUT_DIR ="/log"
        # 日志文件命令格式：模块名_20251112_100149.log
        # 日志文件名中的时间戳表示日志的起始时间
        self.LOG_DIRS_QCRAFT = [
            "/log/qcraft",
            "/log/rox",
        ]
        # [模块名]-[reset_count]-[年]_[月]_[日]_[时]_[分]_[秒].log，时间是日志结束时间
        self.LOG_DIRS_MINIEYE = [
            "/log/kernel",
            "/log/usr",
            "/log/minieye/emb",
            "/log/mcu",
            "/log/avm",
        ]
        # 日志文件命令格式：20251112_100149_INFO.log,只取INFO的日志
        # 日志文件名中的时间戳表示日志的起始时间
        self.LOG_DIRS_BAIDU = [
            "/log/app/map_log/baidu_log",
        ]

        # Qcraft: module_YYYYMMDD_HHMMSS.log   (start time)
        self.RE_QCRAFT = re.compile(r"^(.*)_(\d{8}_\d{6})\.log$")

        # Minieye: module-reset-YYYY_MM_DD_HH_MM_SS.log   (end time)
        self.RE_MINIEYE = re.compile(r"^(.*)-(\d+)-(\d{4}_\d{2}_\d{2}_\d{2}_\d{2}_\d{2})\.log$")

        # Baidu: YYYYMMDD_HHMMSS_INFO.log   (start time)
        self.RE_BAIDU = re.compile(r"^(\d{8}_\d{6})_INFO\.log$")

    def parse_qcraft_file(self, fn):
        m = RE_QCRAFT.match(fn)
        if not m:
            return None
        module, ts_str = m.groups()
        ts_start = datetime.strptime(ts_str, "%Y%m%d_%H%M%S")
        return module, ts_start

    def parse_minieye_file(self, fn):
        m = RE_MINIEYE.match(fn)
        if not m:
            return None
        module, reset, ts_str = m.groups()
        ts_end = datetime.strptime(ts_str, "%Y_%m_%d_%H_%M_%S")
        return module, ts_end

    def parse_baidu_file(self, fn):
        m = RE_BAIDU.match(fn)
        if not m:
            return None
        ts_str = m.group(1)
        ts_start = datetime.strptime(ts_str, "%Y%m%d_%H%M%S")
        module = "baidu_info"     # 固定模块名
        return module, ts_start

    def find_log_packages(self, dir_path):
        modules = {}

        for root, _, files in os.walk(dir_path):
            for fn in files:
                full = os.path.join(root, fn)

                # 1) QCRAFT + ROX
                if dir_path in self.LOG_DIRS_QCRAFT:
                    r = self.parse_qcraft_file(fn)
                    if not r:
                        continue
                    module, ts_start = r
                    modules.setdefault(module, []).append((full, ts_start, None))

                # 2) Minieye 系列
                elif dir_path in self.LOG_DIRS_MINIEYE:
                    r = self.parse_minieye_file(fn)
                    if not r:
                        continue
                    module, ts_end = r
                    modules.setdefault(module, []).append((full, None, ts_end))

                # 3) Baidu map info 日志
                elif dir_path in self.LOG_DIRS_BAIDU:
                    r = self.parse_baidu_file(fn)
                    if not r:
                        continue
                    module, ts_start = r
                    modules.setdefault(module, []).append((full, ts_start, None))

        # --- 补齐开始时间 / 结束时间 ---
        for module, arr in modules.items():
            # 按解析到的时间排序
            arr.sort(key=lambda x: x[1] if x[1] else x[2])

            fixed = []
            for i, (path, ts_start, ts_end) in enumerate(arr):

                # Qcraft + Baidu：ts_start 已有 → 设置 ts_end = next.ts_start
                if ts_start:
                    if i + 1 < len(arr):
                        next_start = arr[i+1][1] or arr[i+1][2]
                        ts_end = next_start
                    else:
                        ts_end = datetime.max

                # Minieye：ts_end 已有 → 设置 ts_start = prev.ts_end
                else:
                    if i == 0:
                        ts_start = datetime.min
                    else:
                        ts_start = fixed[-1][2]

                fixed.append((path, ts_start, ts_end))

            modules[module] = fixed

        return modules

    # -------------------------
    # 根据 start/end 时间查找需要上传的日志
    # -------------------------
    def find_logs_by_range(self, start_ms, end_ms):
        T_start = datetime.utcfromtimestamp(start_ms / 1000)
        T_end   = datetime.utcfromtimestamp(end_ms / 1000)

        matched = []

        for d in self.LOG_DIRS_QCRAFT + self.LOG_DIRS_MINIEYE + self.LOG_DIRS_BAIDU:
            module_map = self.find_log_packages(d)
            for module, files in module_map.items():
                for path, ts_start, ts_end in files:
                    if ts_start <= T_end and ts_end >= T_start:
                        matched.append(path)

        return matched

    # -------------------------
    # 打包日志
    # -------------------------
    def pack_zip(self, output_zip, file_list):
        with zipfile.ZipFile(output_zip, "w", zipfile.ZIP_DEFLATED) as z:
            for f in file_list:
                z.write(f, arcname=str(Path(f).relative_to("/")))
        return output_zip

    def pack_7z_bak(self, out_dir: Path, task: LogUploadTask, file_list):
        """
        按压缩后文件大小超过30MB自动分包。
        每个包都是独立的、可单独解压。
        """

        out_dir = Path(out_dir)
        out_dir.mkdir(parents=True, exist_ok=True)

        # 文件名公共前缀
        ts = datetime.now().strftime("%Y%m%d_%H%M%S")
        prefix = f"{ts}_QROX_{self._vin}_{task.seq_no}_ADCULog"

        package_index = 1
        current_files = []
        output_info = []

        def get_out_file(idx):
            """生成带序号的压缩包文件名"""
            if idx == 1 and len(file_list) == 1:
                return out_dir / f"{prefix}.7z"
            return out_dir / f"{prefix}_{idx}.7z"

        # 开始生成第一个包
        current_out_file = get_out_file(package_index)

        # -----------------------------
        # 启动新压缩包函数
        # -----------------------------
        def start_new_package(idx):
            out_file = get_out_file(idx)
            if out_file.exists():
                out_file.unlink()
            return out_file

        # -----------------------------
        # 依次将文件添加到压缩包
        # -----------------------------
        for f in file_list:

            # 尝试将 f 添加到当前包中
            current_files.append(f)

            # 重新创建当前7z文件（覆盖写入）
            if current_out_file.exists():
                current_out_file.unlink()

            # 压缩当前文件集合
            cmd = [
                "7zz", "a",
                "-t7z",
                "-m0=lzma2",
                "-mx=5",
                "-ms=on",
                str(current_out_file)
            ] + current_files

            subprocess.run(cmd, check=True)

            # 查看压缩包大小
            compressed_size = os.path.getsize(current_out_file)

            # -----------------------------
            # 超过30MB → 移除这个文件，开启新的包
            # -----------------------------
            if compressed_size > self.MAX_SIZE:
                # 还原：先删除这个包
                current_out_file.unlink()

                # 移除最后这个文件
                current_files.pop()

                # 重新压缩（去掉最后一个文件）
                if current_files:
                    subprocess.run([
                        "7zz", "a",
                        "-t7z",
                        "-m0=lzma2",
                        "-mx=5",
                        "-ms=on",
                        str(current_out_file)
                    ] + current_files, check=True)

                # 记录这个包
                size_final = os.path.getsize(current_out_file)
                output_info.append({
                    "file": str(current_out_file),
                    "size_bytes": size_final,
                    "size_mb": round(size_final / (1024*1024), 3)
                })

                # 开启新的包
                package_index += 1
                current_out_file = start_new_package(package_index)
                current_files = [f]   # 新包第一个文件

                # 压缩新包
                subprocess.run([
                    "7zz", "a",
                    "-t7z",
                    "-m0=lzma2",
                    "-mx=5",
                    "-ms=on",
                    str(current_out_file)
                ] + current_files, check=True)

        # -----------------------------
        # 处理最后一个包
        # -----------------------------
        if current_out_file.exists():
            size_final = os.path.getsize(current_out_file)
            output_info.append({
                "file": str(current_out_file),
                "size_bytes": size_final,
                "size_mb": round(size_final / (1024 * 1024), 3)
            })

        return output_info

    def pack_7z(self, out_dir: Path, task: LogUploadTask, file_list):
        out_dir = Path(out_dir)
        out_dir.mkdir(parents=True, exist_ok=True)

        ts = datetime.now().strftime("%Y%m%d_%H%M%S")

        base_name = f"{ts}_QROX_{self._vin}_{task.seq_no}_ADCULog"
        archive_path = out_dir / f"{base_name}.7z"

        # 直接使用7z自动分卷（每卷30MB）
        cmd = [
            "7zz", "a",
            "-t7z",
            "-m0=lzma2",
            "-mx=5",
            "-ms=on",
            f"-v{self.MAX_SIZE}",       # ★ 每卷大小（例：30m）
            str(archive_path)
        ] + [str(Path(f)) for f in file_list]

        subprocess.run(cmd, check=True)

        # 检查分卷文件
        part_files = sorted(out_dir.glob(f"{base_name}.7z.*"))

        # =============== 情况1：无分卷 → 只有一个文件 xxx.7z ===============
        if len(part_files) == 0:
            return [archive_path]

        # =============== 情况2：有分卷 → 返回 xxx.7z.001, xxx.7z.002... ===============
        # 删除空壳 xxx.7z（7z分卷时会生成空的头文件）
        if archive_path.exists():
            archive_path.unlink()

        return [str(p) for p in part_files]

    # -------------------------
    # 上层接口
    # 输出文件格式：20250826_142206_QROX_HJ4ABBHK2SNXXXXXX_SeqNo_ADCULog
    # -------------------------
    def export_logs(self, task: LogUploadTask, out_dir: Path):
        logger.info(f"start_time_ms={task.start_time_ms}")
        logger.info(f"end_time_ms  ={task.end_time_ms}")
        logger.info(f"file_name    ={task.file_name}")
        logger.info(f"path         ={task.path}")
        logger.info(f"seq_no       ={task.seq_no}")

        # FIX：必须加 self.
        files = self.find_logs_by_range(task.start_time_ms, task.end_time_ms)

        if not files:
            logger.info("No logs found.")
            return None

        out_file = self.pack_7z(out_dir, files)
        logger.info(f"Packed {len(files)} logs → {out_file}")
        return out_file

    def upload_logs(self, task: LogUploadTask):
        logger.info(f"start_time_ms={task.start_time_ms}")
        logger.info(f"end_time_ms  ={task.end_time_ms}")
        logger.info(f"file_name    ={task.file_name}")
        logger.info(f"path         ={task.path}")
        logger.info(f"seq_no       ={task.seq_no}")

        upload_files = self.export_logs(task,self.OUTPUT_DIR)

        self._client.upload(pathlib.Path(upload_files), extra_params={'seqNo': task.seq_no})
