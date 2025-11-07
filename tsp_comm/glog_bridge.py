# glog_bridge.py
# -*- coding: utf-8 -*-
# 2025 ROX Inc. All rights reserved.

import builtins
import logging
import sys

# ===============================
# 绑定 C++ glog 接口
# ===============================
# 这里假设 C++ 已通过 pybind11 导出了 py_log_to_glog(msg:str, level:str, file:str, line:int)
# level 可以是 "DEBUG", "INFO", "WARNING", "ERROR", "FATAL"

def bind_glog():
    """初始化 Python 日志到 C++ glog 的桥接"""

    if hasattr(builtins, "py_log_to_glog"):
        # 已绑定，无需重复绑定
        return

    # 为内置模块添加函数占位（实际由 C++ 提供）
    builtins.py_log_to_glog = lambda msg, level, file, line: None

    # 自定义 handler
    class GlogHandler(logging.Handler):
        def emit(self, record):
            try:
                msg = self.format(record)
                level = record.levelname  # DEBUG, INFO, WARNING, ERROR, CRITICAL
                file = record.pathname
                line = record.lineno
            except Exception:
                msg = str(record)
                level = "INFO"
                file = "<unknown>"
                line = 0
            # 调用 C++ glog 接口
            builtins.py_log_to_glog(msg, level, file, line)

    # 给 root logger 添加 glog handler（避免重复添加）
    logger = logging.getLogger()
    if not any(isinstance(h, GlogHandler) for h in logger.handlers):
        handler = GlogHandler()
        formatter = logging.Formatter(
            '[PYTHON] %(asctime)s - %(levelname)s - %(name)s - %(message)s'
        )
        handler.setFormatter(formatter)
        logger.addHandler(handler)

    # 可选：将 root logger 级别设置为 DEBUG，让所有日志都能输出
    logger.setLevel(logging.DEBUG)
    # 不向上级传播，避免重复打印
    logger.propagate = False

# 自动绑定
bind_glog()
