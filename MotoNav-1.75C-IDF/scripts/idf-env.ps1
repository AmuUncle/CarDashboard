# MotoNav-1.75C-IDF — 加载 ESP-IDF v5.5.6 环境（PLAN-001 §2）
# 工具链根目录由老大指定：D:\esp556
# 用法：在 PowerShell 中 `. .\scripts\idf-env.ps1`（点源，环境变量留在当前会话）
$env:IDF_TOOLS_PATH = "D:\esp556"
# 固定用随附的 Python 3.11.15，避免系统 PATH 里的 Python 3.15 让 activate.py 找错 venv
$env:PATH = "D:\esp556\tools\python;D:\esp556\tools\python\Scripts;" + $env:PATH
& "D:\esp556\v5.5.6\esp-idf\export.ps1"
