#!/bin/bash
# vcpkg 代理环境配置脚本
# 将 vcpkg 下载代理到本地代理服务器 127.0.0.1:26561

export HTTP_PROXY="http://127.0.0.1:26561"
export HTTPS_PROXY="http://127.0.0.1:26561"
export ALL_PROXY="http://127.0.0.1:26561"
export NO_PROXY="localhost,127.0.0.1,::1"

echo "vcpkg 代理环境已配置:"
echo "  HTTP_PROXY=$HTTP_PROXY"
echo "  HTTPS_PROXY=$HTTPS_PROXY"
echo "  ALL_PROXY=$ALL_PROXY"
echo "  NO_PROXY=$NO_PROXY"
