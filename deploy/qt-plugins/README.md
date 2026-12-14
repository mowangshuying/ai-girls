deploy/qt-plugins —— CI 打包的 Qt 插件兜底源
=============================================

为什么存在
----------
GitHub runner 的 aqt 安装 Qt 6.9.0 (win64_msvc2022_64) **不含**
`plugins\imageformats\qwebp.dll`（2026-12-14 实测，run 49258509841：Test-Path
False 直接证实）。而本程序的 106 张精灵图全部是 WebP——没有这个插件一张都
渲染不出来。scripts/package.ps1 的插件兜底段按以下顺序解析：

  1. runner 的 Qt 安装（qmake prefix 同级的 plugins\）——本机开发时命中这里；
  2. 本目录（deploy\qt-plugins\）——runner 上 Qt 安装缺文件时的兜底源。

哪些文件
--------
仅限 verify 清单要求的、runner Qt 安装缺失的插件。当前只有
`imageformats\qwebp.dll`（550,024 字节）。

来源与许可
----------
qwebp.dll 取自本机官方在线安装器的 Qt 6.9.0 (msvc2022_64) 安装
（C:\Qt\6.9.0\msvc2022_64\plugins\imageformats\），与 windeployqt 随包分发的
其它 Qt DLL 同源同许可：Qt 6 LGPLv3 / 商业双许可，动态链接方式分发
（LGPL 合规说明与仓库其余部分一致，见包内 RELEASE-NOTES.txt「许可与限制」）。

更新纪律
--------
升级 Qt 版本时从新安装器重新拷贝对应文件；不要往这里堆 windeployqt 已能
部署的插件——兜底清单（package.ps1 里的 foreach）与 verify 清单保持一致，
新文件必须两处同步并配一条失败模式记录（AGENTS.md）。
