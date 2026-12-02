# MotoNav-1.75C-IDF — 加载 ESP-IDF v5.5.6 环境（PLAN-001 §2）
# 工具链根目录：优先原约定 D:\esp556，缺失时退回标准安装 D:\Espressif
# 用法：在 PowerShell 中 `. .\scripts\idf-env.ps1`（点源，环境变量留在当前会话）
$IdfHome = "D:\esp556"
$IdfRoot = "D:\esp556\v5.5.6\esp-idf"
if (-not (Test-Path $IdfRoot)) {
    $IdfHome = "D:\Espressif\tools"
    $IdfRoot = "D:\Espressif\esp\v5.5.6\esp-idf"
}
$env:IDF_TOOLS_PATH = $IdfHome
# 固定用 IDF 随附的 Python，避免系统 PATH 里的其他 Python 让 activate.py 找错 venv
$env:PATH = "$IdfHome\python;$IdfHome\python\Scripts;" + $env:PATH
& $IdfRoot\export.ps1
