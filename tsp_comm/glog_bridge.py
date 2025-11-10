# glog_bridge.py
# -*- coding: utf-8 -*-
# 2025 ROX Inc. All rights reserved.

import builtins
import logging

def bind_glog():
    """初始化 Python 日志到 C++ glog 的桥接"""
    # 移除 root logger 的所有默认 handler（防止输出到屏幕）
    logger = logging.getLogger()
    for h in logger.handlers[:]:
        logger.removeHandler(h)

    # 自定义 GlogHandler，将日志发送给 C++ glog
    class GlogHandler(logging.Handler):
        def emit(self, record):
            try:
                msg = self.format(record)
                level = record.levelname
                file  = record.pathname
                line  = record.lineno
            except Exception:
                msg = str(record)
                level = "INFO"
                file = "<unknown>"
                line = 0
            builtins.py_log_to_glog(msg, level, file, line)

    # 添加 handler（避免重复添加）
    if not any(isinstance(h, GlogHandler) for h in logger.handlers):
        handler = GlogHandler()
        formatter = logging.Formatter(
            '%(asctime)s - %(levelname)s - %(name)s - %(filename)s:%(lineno)d - %(message)s'
        )
        handler.setFormatter(formatter)
        logger.addHandler(handler)

    logger.setLevel(logging.DEBUG)
    for name in logging.root.manager.loggerDict:
        logging.getLogger(name).propagate = False

# 自动执行绑定
bind_glog()
