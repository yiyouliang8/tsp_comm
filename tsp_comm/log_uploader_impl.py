import argparse
import datetime
import logging
import os
import shutil
import subprocess
import time
from tsp_api_client import APIClient
import builtins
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

class LogUploaderImpl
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
        self.LOG_DIRS = [
            "/log/qcraft",
            "/log/app/map_log/baidu_log",
            "/log/rox",
            "/log/kernel",
            "/log/usr",
            "/log/minieye/emb",
            "/log/mcu",
            "/log/avm",
        ]
    def extract_ts(self,fn):
        """从文件名中解析时间戳 (datetime)"""
        m = FILENAME_RE.match(fn)
        if not m:
            return None
        ds, ts = m.groups()
        return datetime.strptime(ds + ts, "%Y%m%d%H%M%S")
    def find_log_packages(self, dir_path):
        """在一个目录中找出所有日志文件，并返回按时间排序的列表 [(path, ts), ...]"""
        files = []
        for root, _, file_list in os.walk(dir_path):
            for fn in file_list:
                ts = extract_ts(fn)
                if ts:
                    full = os.path.join(root, fn)
                    files.append((full, ts))

        files.sort(key=lambda x: x[1])
        return files
        
    def find_logs_by_range(self,start_ms,end_ms):
        '''
        /log/qcraft
        /log/app/map_log/baidu_log
        /log/rox
        /log/kernel
        /log/usr
        /log/minieye/emb/ 
        /log/mcu
        /log/avm/
        '''
        # module_YYYYMMDD_HHMMSS.log
        FILENAME_RE = re.compile(r".*_(\d{8})_(\d{6})\.log$")
        T_start = datetime.utcfromtimestamp(start_ms / 1000)
        T_end   = datetime.utcfromtimestamp(end_ms / 1000)
        matched = []
        
        for d in self.LOG_DIRS:
            pkg_list = find_log_packages(d)
            if not pkg_list:
                continue

            # 计算每个文件的时间区间：F_start ~ F_end
            for i, (path, ts_start) in enumerate(pkg_list):
                if i + 1 < len(pkg_list):
                    ts_end = pkg_list[i + 1][1]
                else:
                    ts_end = datetime.max  # 最后一个文件，无上限

                # 是否与指令区间重叠?
                # 条件：F_start <= T_end AND F_end >= T_start
                if ts_start <= T_end and ts_end >= T_start:
                    matched.append(path)
        return matched
    def export_logs(self,task: LogUploadTask, out_zip):
        log.info("task.start_time_ms=",task.start_time_ms)
        log.info("task.end_time_ms  =",task.end_time_ms)
        log.info("task.file_name    =",task.file_name)
        log.info("task.path         =",task.path)
        log.info("task.seq_no       =",task.seq_no)
        files = find_logs_by_range(task.start_time_ms, task.end_time_ms)
        if not files:
            print("No logs found.")
            return None

        pack_zip(out_zip, files)
        print(f"Packed {len(files)} logs → {out_zip}")
        return out_zip
    def pack_zip(self, output_zip, file_list):
        with zipfile.ZipFile(output_zip, "w", zipfile.ZIP_DEFLATED) as z:
            for f in file_list:
                z.write(f, arcname=str(Path(f).relative_to("/")))
        return output_zip