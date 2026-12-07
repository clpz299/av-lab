# push_pull.ps1 —— SRS 集群推流 / 拉流验证命令骨架（Windows PowerShell）
#
# 用途：在 SRS 集群启动后（见 docker-compose.yml），用 ffmpeg 向 origin 推一路测试流，
#       再从 edge 用 RTMP / HTTP-FLV / HLS 拉流，验证「回源 -> 多协议分发」是否打通。
#
# 前置：本机已安装 ffmpeg；SRS 集群已通过 `docker compose up -d` 启动。
# 说明：以下命令为命令骨架，参数（端口/流名/IP）请按实际环境调整；本机未验证。

$ErrorActionPreference = 'Stop'

$Origin   = 'rtmp://127.0.0.1:1935/live/test'     # 推流到 origin（1935）
$Edge1Rtmp = 'rtmp://127.0.0.1:1936/live/test'    # 从 edge1 拉流（1936 -> 1935）
$Edge1Flv  = 'http://127.0.0.1:8181/live/test.flv'   # 从 edge1 拉 HTTP-FLV
$Edge1Hls  = 'http://127.0.0.1:8181/live/test.m3u8'  # 从 edge1 拉 HLS

# 1) 用合成源（testsrc2 + 正弦音）推流到 origin；-re 按实时帧率推，模拟直播节奏
# ffmpeg -re -f lavfi -i testsrc2=size=640x360:rate=25 `
#        -f lavfi -i sine=frequency=440 `
#        -c:v libx264 -preset veryfast -tune zerolatency -g 50 `
#        -c:a aac -f flv $Origin

# 2) 从 edge 拉 RTMP 流并落地为文件（验证 edge 已回源 origin）
# ffmpeg -i $Edge1Rtmp -c copy -t 10 out_edge_rtmp.flv

# 3) 从 edge 拉 HTTP-FLV（浏览器 / 播放器可用同一地址）
# ffmpeg -i $Edge1Flv -c copy -t 10 out_edge_flv.flv

# 4) 从 edge 拉 HLS
# ffmpeg -i $Edge1Hls -c copy -t 10 out_edge_hls.ts

Write-Host 'SRS push_pull 命令骨架（请取消注释对应命令后执行）'
