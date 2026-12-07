cmake_minimum_required(VERSION 3.15)

# 模块：L3-01 运营级流媒体服务器：SRS 集群
# 产出：SRS（Simple Realtime Server）源站(origin)/边缘(edge)集群的配置骨架与架构文档
#
# 本模块不是 CMake 原生目标：SRS 是独立服务进程，通过可执行文件或 Docker 容器运行，
# 与本仓库的 C/C++ 构建、ctest 无关。本机（Windows）默认既没有 SRS 可执行文件、
# 也没有 Docker，无法端到端运行，故这里仅做「依赖探测 + 状态提示」，
# 不注册任何 add_executable / add_test。配置骨架见本目录 config/，详见 README.md。

find_program(_srs NAMES srs)
find_program(_docker NAMES docker)

if(_srs OR _docker)
    if(_srs)
        message(STATUS "[L3-01] 检测到 SRS 可执行文件: ${_srs}")
    endif()
    if(_docker)
        message(STATUS "[L3-01] 检测到 Docker: ${_docker}")
    endif()
    message(STATUS "[L3-01] 可用 docker compose 启动集群：cd modules/L3-01-srs-cluster/config && docker compose up -d")
else()
    message(STATUS "[L3-01] 未检测到 SRS/Docker，跳过；本模块为脚手架，配置骨架见 config/")
endif()

# 不注册任何 add_executable / add_test —— SRS 为外部服务进程，非 CMake 目标。
