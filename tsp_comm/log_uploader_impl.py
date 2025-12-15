import argparse
import logging
import os
import shutil
import subprocess
import time
from tsp_api_client import APIClient
import builtins
import re
import signal

#import pytz
from datetime import timezone, timedelta
from pathlib import Path
from datetime import datetime
import glog_bridge
logger = logging.getLogger(__name__)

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
        self.RE_MINIEYE = re.compile(r"^(.*)-(\d+)-(\d{4}_\d{2}_\d{2}_\d{2}_\d{2}_\d{2})\.Log$")

        # Baidu: YYYYMMDD_HHMMSS_INFO.log   (start time)
        #self.RE_BAIDU = re.compile(r"^(\d{8}_\d{6})_INFO\.log$")
        self.RE_BAIDU = re.compile(r"^(\d{8}_\d{6})_([A-Z]+)\.log$")

        self.COMPRESS_RETRIES = 3

        #self.local_tz = pytz.timezone("Asia/Shanghai")

    def set_wifi_status(self, wifi_available: bool):
        self._client.set_wifi_status(wifi_available);

    def parse_qcraft_file(self, fn):
        m = self.RE_QCRAFT.match(fn)
        if not m:
            return None
        module, ts_str = m.groups()
        ts_start = datetime.strptime(ts_str, "%Y%m%d_%H%M%S")
        return module, ts_start

    def parse_minieye_file(self, fn):
        m = self.RE_MINIEYE.match(fn)
        if not m:
            return None
        module, reset, ts_str = m.groups()
        ts_end = datetime.strptime(ts_str, "%Y_%m_%d_%H_%M_%S")
        return module, ts_end

    def parse_baidu_file(self, fn):
        m = self.RE_BAIDU.match(fn)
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
                #logger.info(f"path    ={path}")
                #logger.info(f"ts_start={ts_start}")
                #logger.info(f"ts_end  ={ts_end}")

            modules[module] = fixed

        return modules

    # -------------------------
    # 根据 start/end 时间查找需要上传的日志
    # -------------------------
    def find_logs_by_range(self, start_time_ms: int, end_time_ms: int):
        logger.info("in find_logs_by_range")

        start_time_local = datetime.fromtimestamp(start_time_ms / 1000)
        end_time_local   = datetime.fromtimestamp(end_time_ms   / 1000)

        logger.info(f"start_time_local={start_time_local}")
        logger.info(f"end_time_local  ={end_time_local}")

        matched = []

        for d in self.LOG_DIRS_QCRAFT + self.LOG_DIRS_MINIEYE + self.LOG_DIRS_BAIDU:
            module_map = self.find_log_packages(dir_path=d)
            for module, files in module_map.items():
                for path, ts_start, ts_end in files:
                    logger.info(f"find_logs_by_range path    ={path}")
                    logger.info(f"find_logs_by_range ts_start={ts_start}")
                    logger.info(f"find_logs_by_range ts_end  ={ts_end}")
                    if ts_start is None or ts_end is None:
                        continue  # 如果时间无效，跳过该文件
                    if ts_start <= end_time_local and ts_end >= start_time_local:
                        matched.append(path)
                        logger.info(f"find_logs_by_range matched path    ={path}")

        return matched

    def pack_7z_groups(self, out_dir: Path, seq_no: str, file_list: list, num_groups: int = 3):
        """
        将文件按大小平均分成 num_groups 组，每组压缩成独立的 7z 文件。
        返回压缩后的 7z 文件列表。
        """
        out_dir = Path(out_dir)
        out_dir.mkdir(parents=True, exist_ok=True)
    
        # ---------- 预处理文件 ----------
        valid_files = []
        for f in file_list:
            p = Path(f)
            if not p.exists():
                logger.error(f"[pack_7z_groups] file not exist: {p}")
                continue
            if not p.is_file():
                logger.warning(f"[pack_7z_groups] {p} is not a regular file, skip.")
                continue
            try:
                size = p.stat().st_size
                if size == 0:
                    logger.warning(f"[pack_7z_groups] file {p} is empty, but will include.")
            except Exception as e:
                logger.error(f"[pack_7z_groups] cannot stat file {p}: {e}")
                continue
            valid_files.append((p, size))
    
        if not valid_files:
            logger.warning("[pack_7z_groups] No valid source files, nothing to pack.")
            return []
    
        # 按大小降序排序：贪心均衡
        valid_files.sort(key=lambda x: x[1], reverse=True)
    
        # ---------- 分组 ----------
        groups = [[] for _ in range(num_groups)]
        sizes = [0] * num_groups
    
        for p, size in valid_files:
            idx = sizes.index(min(sizes))
            groups[idx].append(p)
            sizes[idx] += size
    
        # 删除空组
        groups = [g for g in groups if g]
        if not groups:
            logger.warning("[pack_7z_groups] All groups are empty after distribution.")
            return []
    
        logger.info(f"[pack_7z_groups] Created {len(groups)} groups with total files: {sum(len(g) for g in groups)}")
    
        ts = datetime.now().strftime("%Y%m%d_%H%M%S")
        archive_files = []
    
        # 检查7z命令是否可用，支持多种版本
        sevenzip_cmd = None
        for cmd in ["7zzs", "7zz", "7z"]:
            try:
                result = subprocess.run([cmd, "--help"], 
                                      capture_output=True, 
                                      text=True,
                                      timeout=2)
                if result.returncode == 0 or "7-Zip" in result.stdout:
                    sevenzip_cmd = cmd
                    logger.info(f"[pack_7z_groups] Found 7z command: {cmd}")
                    break
            except (FileNotFoundError, subprocess.TimeoutExpired):
                continue
        
        if not sevenzip_cmd:
            logger.error("[pack_7z_groups] No 7z command available (tried: 7zzs, 7zz, 7z)")
            return []
    
        # ---------- 压缩 ----------
        for idx, group in enumerate(groups, start=1):
            if not group:
                logger.info(f"[pack_7z_groups] group {idx} is empty, skip.")
                continue
    
            # 安全获取VIN后缀
            vin_suffix = self._vin[-6:] if self._vin and len(self._vin) >= 6 else "UNKNOWN"
            archive_name = f"{ts}_QROX_{vin_suffix}_{seq_no}_{idx}.7z"
            archive_path = out_dir / archive_name
    
            logger.info(f"[pack_7z_groups] Processing group {idx} (originally {len(group)} files)")
    
            attempt = 0
            max_attempts = self.COMPRESS_RETRIES + 1
            success = False
            
            while attempt < max_attempts and not success:
                attempt += 1
                try:
                    logger.info(f"[pack_7z_groups] Attempt {attempt}/{max_attempts} for group {idx}")
                    
                    # ===== 关键修改：每次尝试前都检查文件是否存在 =====
                    # 过滤掉不存在的文件
                    existing_files = []
                    for p in group:
                        if p.exists():
                            try:
                                # 再次检查文件是否可访问
                                p.stat()
                                existing_files.append(p)
                            except Exception as e:
                                logger.warning(f"[pack_7z_groups] File {p} exists but cannot access: {e}")
                        else:
                            logger.warning(f"[pack_7z_groups] File disappeared before compression attempt {attempt}: {p}")
                    
                    if not existing_files:
                        logger.warning(f"[pack_7z_groups] All files in group {idx} disappeared, skipping this group")
                        break
                    
                    # 记录过滤结果
                    if len(existing_files) < len(group):
                        logger.warning(f"[pack_7z_groups] Filtered {len(group) - len(existing_files)} non-existent files, "
                                     f"compressing {len(existing_files)} files")
                    # ===== 关键修改结束 =====
                    
                    # 重试前清理之前失败的压缩文件
                    if archive_path.exists():
                        try:
                            archive_path.unlink()
                            logger.info(f"[pack_7z_groups] Cleaned previous failed archive")
                        except Exception as e:
                            logger.warning(f"[pack_7z_groups] Failed to clean previous archive: {e}")
    
                    # 构建命令 - 使用过滤后的文件列表
                    cmd = [
                        sevenzip_cmd, "a",
                        "-t7z",
                        "-m0=lzma2",
                        "-mx=5",            # 压缩级别5（平衡）
                        "-ms=on",           # 固实模式
                        "-y",               # 对所有提示回答Yes
                        "-ssw",             # 压缩正在写入的文件
                        str(archive_path)
                    ] + [str(p) for p in existing_files]
    
                    # 只记录文件数量，避免日志过长
                    logger.info(f"[pack_7z_groups] Compressing {len(existing_files)} files in group {idx}")
                    if len(existing_files) <= 10:
                        for p in existing_files:
                            try:
                                size = p.stat().st_size
                                logger.info(f"    {p.name} ({size/1024:.1f}KB)")
                            except:
                                logger.info(f"    {p.name}")
                    else:
                        for p in existing_files[:3]:
                            try:
                                size = p.stat().st_size
                                logger.info(f"    {p.name} ({size/1024:.1f}KB)")
                            except:
                                logger.info(f"    {p.name}")
                        logger.info(f"    ... and {len(existing_files) - 3} more files")
    
                    # 执行压缩命令
                    result = subprocess.run(
                        cmd,
                        capture_output=True,
                        text=True,
                        encoding='utf-8',
                        errors='ignore',
                        timeout=300,  # 5分钟超时
                        env={**os.environ, 'LANG': 'C', 'LC_ALL': 'C'}  # 统一语言环境
                    )
    
                    # 处理压缩结果
                    if result.returncode == 0:
                        # 完全成功
                        if archive_path.exists():
                            file_size = archive_path.stat().st_size
                            if file_size > 0:
                                logger.info(f"[pack_7z_groups] group {idx} OK -> {archive_path} ({file_size/1024/1024:.1f}MB)")
                                archive_files.append(str(archive_path))
                                success = True
                                break
                            else:
                                logger.error(f"[pack_7z_groups] Archive created but empty: {archive_path}")
                        else:
                            logger.error(f"[pack_7z_groups] Archive not created: {archive_path}")
                    elif result.returncode == 1:
                        # 有警告，检查是否生成了有效压缩文件
                        if archive_path.exists():
                            file_size = archive_path.stat().st_size
                            if file_size > 0:
                                # 成功但有警告
                                logger.warning(f"[pack_7z_groups] group {idx} completed with warnings (rc=1) -> "
                                             f"{archive_path} ({file_size/1024/1024:.1f}MB)")
                                
                                # 记录警告信息（但不要当作错误）
                                if result.stdout:
                                    warn_lines = [line.strip() for line in result.stdout.split('\n') 
                                               if line.strip() and ('warning' in line.lower() or 'cannot open' in line.lower())]
                                    for warn in warn_lines[:2]:
                                        logger.warning(f"[pack_7z_groups] 7z warning: {warn}")
                                
                                if result.stderr:
                                    warn_lines = [line.strip() for line in result.stderr.split('\n') 
                                               if line.strip() and ('warning' in line.lower() or 'errno=2' in line.lower())]
                                    for warn in warn_lines[:2]:
                                        logger.warning(f"[pack_7z_groups] 7z warning: {warn}")
                                
                                archive_files.append(str(archive_path))
                                success = True
                                break
                            else:
                                logger.error(f"[pack_7z_groups] Archive created but empty (rc=1): {archive_path}")
                        else:
                            logger.error(f"[pack_7z_groups] Archive not created (rc=1): {archive_path}")
                    else:
                        # 严重错误
                        logger.error(f"[pack_7z_groups] 7zz failed (attempt {attempt}/{max_attempts}), returncode: {result.returncode}")
                        
                        # 提取并记录错误信息
                        error_info = []
                        if result.stdout:
                            lines = [line.strip() for line in result.stdout.split('\n') if line.strip()]
                            for line in lines:
                                if 'error' in line.lower() or 'fail' in line.lower():
                                    error_info.append(f"stdout: {line}")
                        if result.stderr:
                            lines = [line.strip() for line in result.stderr.split('\n') if line.strip()]
                            for line in lines[:3]:  # 只显示前3行错误
                                error_info.append(f"stderr: {line}")
                        
                        if error_info:
                            for err in error_info[:5]:  # 最多显示5条错误
                                logger.error(f"[pack_7z_groups] {err}")
                        
                        # 检查是否为致命错误
                        stderr_lower = (result.stderr or "").lower()
                        if result.returncode == 2 or "cannot open the file as" in stderr_lower:
                            logger.error(f"[pack_7z_groups] Fatal error, stopping retries for group {idx}")
                            break
                    
                    # 重试前等待（指数退避）
                    if attempt < max_attempts:
                        wait_time = 2 ** attempt  # 2, 4, 8秒
                        logger.info(f"[pack_7z_groups] Waiting {wait_time}s before retry...")
                        time.sleep(wait_time)
                            
                except subprocess.TimeoutExpired:
                    logger.error(f"[pack_7z_groups] Timeout after 300s (attempt {attempt}/{max_attempts})")
    
                    # 超时后尝试清理可能挂起的进程
                    try:
                        for proc in psutil.process_iter(['name', 'cmdline']):
                            try:
                                if sevenzip_cmd in proc.info['name'] or \
                                   (proc.info['cmdline'] and sevenzip_cmd in ' '.join(proc.info['cmdline'])):
                                    proc.terminate()
                                    logger.info(f"[pack_7z_groups] Terminated stuck 7z process: {proc.pid}")
                            except (psutil.NoSuchProcess, psutil.AccessDenied):
                                pass
                    except ImportError:
                        pass  # psutil不可用
                    
                    if attempt < max_attempts:
                        wait_time = 30  # 超时后等待30秒
                        logger.info(f"[pack_7z_groups] Waiting {wait_time}s after timeout...")
                        time.sleep(wait_time)
                        
                    # 超时不视为致命错误，继续重试
                    
                except Exception as e:
                    logger.error(f"[pack_7z_groups] Unexpected exception (attempt {attempt}/{max_attempts}): {type(e).__name__}: {str(e)}")
                    
                    if attempt < max_attempts:
                        wait_time = 5
                        logger.info(f"[pack_7z_groups] Waiting {wait_time}s after exception...")
                        time.sleep(wait_time)
                
            if not success:
                logger.error(f"[pack_7z_groups] Failed to compress group {idx} after {attempt} attempts")
                # 清理残留文件
                if archive_path.exists():
                    try:
                        archive_path.unlink()
                        logger.info(f"[pack_7z_groups] Cleaned up failed archive")
                    except Exception as e:
                        logger.error(f"[pack_7z_groups] Failed to cleanup: {e}")
    
        # 最终统计
        if archive_files:
            logger.info(f"[pack_7z_groups] Compression completed: {len(archive_files)}/{len(groups)} groups successful")
        else:
            logger.warning("[pack_7z_groups] No archives were created")
    
        return archive_files

    # -------------------------
    # 打包压缩日志
    # -------------------------
    def pack_7z(self, out_dir: Path, seq_no: str, file_list: list):
        out_dir = Path(out_dir)
        out_dir.mkdir(parents=True, exist_ok=True)

        # 按时间生成文件名
        ts = datetime.now().strftime("%Y%m%d_%H%M%S")
        base_name = f"{ts}_QROX_{self._vin}_{seq_no}_ADCULog"
        archive_path = out_dir / f"{base_name}.7z"

        # 使用 7z 进行普通压缩（不分卷）
        cmd = [
            "7zz", "a",
            "-t7z",        # 7z 格式
            "-m0=lzma2",   # LZMA2 算法
            "-mx=5",       # 压缩强度（5 兼顾速度）
            "-ms=on",      # solid mode 开启
            str(archive_path)
        ] + [str(Path(f)) for f in file_list]

        subprocess.run(cmd, check=True)

        # 返回单文件路径
        return [str(archive_path)]

    # -------------------------
    # 上层接口
    # 输出文件格式：20250826_142206_QROX_HJ4ABBHK2SNXXXXXX_SeqNo_ADCULog
    # -------------------------
    def export_logs(self, start_time_ms: int, end_time_ms: int, file_name: str, path: str,seq_no: str, out_dir: Path):
        logger.info("in export_logs")
        #logger.info(f"start_time_ms={start_time_ms}")
        #logger.info(f"end_time_ms  ={end_time_ms}")
        #logger.info(f"seq_no       ={seq_no}")

        # FIX：必须加 self.
        files = self.find_logs_by_range(start_time_ms=start_time_ms, end_time_ms=end_time_ms)

        if not files:
            logger.info("No logs found.")
            return None

        out_file = self.pack_7z_groups(out_dir=out_dir, seq_no=seq_no, file_list=files, num_groups=3)
        # 打印/输出最终压缩文件列表
        logger.info(f"Exported log files: {out_file}")

        return out_file

    def upload_logs(self, start_time_ms: int, end_time_ms: int, file_name: str, path: str,seq_no: str):
        logger.info("in upload_logs")
        #logger.info(f"start_time_ms={start_time_ms}")
        #logger.info(f"end_time_ms  ={end_time_ms}")
        #logger.info(f"file_name    ={file_name}")
        #logger.info(f"path         ={path}")
        #logger.info(f"seq_no       ={seq_no}")

        upload_files = self.export_logs(start_time_ms=start_time_ms, end_time_ms=end_time_ms,file_name=file_name, path=path, seq_no=seq_no, out_dir=self.OUTPUT_DIR)
        if not upload_files:
            logger.info("No files to upload.")
            return

        # 依次上传每个文件
        for f in upload_files:
            f_path = Path(f) 
            logger.info(f"begain Uploading file: {f_path}")
            self._client.upload(f_path, extra_params={'seqNo': seq_no})
            if os.path.exists(f_path) and os.access(f_path, os.W_OK):
                os.remove(f_path)
            logger.info(f"end Uploading file: {f_path}")
