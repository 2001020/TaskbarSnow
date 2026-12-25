# TaskbarSnow

让 Windows 桌面下雪，并在任务栏上慢慢积起来的小软件。只有一个 exe，双击即可运行，无需安装。

## 下载

在 [Releases](https://github.com/2001020/TaskbarSnow/releases) 页面下载 `TaskbarSnow.exe`。支持 64 位 Windows 10（1703 及以上）和 Windows 11。

程序没有数字签名，首次运行时 SmartScreen 可能会提示，点击“更多信息”再选择“仍要运行”即可。

## 使用

运行后立即开始下雪，右键点击托盘图标打开菜单：

| 菜单项 | 作用 |
| --- | --- |
| 重置积雪厚度 | 清空积雪，从零重新开始 |
| 设置 | 调整从零积满所需的时间（1 到 1440 分钟，默认 5 分钟）和雪花大小（50% 到 400%） |
| 退出 | 关闭程序 |

Windows 11 默认会把新图标收进任务栏右侧的折叠区，点击向上的箭头就能看到。

## 行为说明

- 雪层位于桌面壁纸之上、桌面图标之下。使用 Wallpaper Engine 等动态壁纸时，雪层在动态壁纸之上。
- 雪层不接收鼠标和键盘操作，打开的窗口会正常遮住它。
- 积满后不再增厚。积雪进度不会保存，每次启动都从零开始。
- 某个显示器上有应用最大化或全屏时，该显示器的积雪和雪花会隐藏并停止绘制，退出后恢复。期间积雪仍按时间增长。
- 设置保存在注册表 `HKEY_CURRENT_USER\Software\TaskbarSnow`，不会在 exe 旁边生成文件。

## 自行构建

需要 Visual Studio 2022（含 C++ 桌面开发）和 CMake：

```bash
cmake -S . -B build -A x64
cmake --build build --config Release
```

成品为 `build/Release/TaskbarSnow.exe`。创建 `v` 开头的标签后，CI 会构建、测试并把 exe 发布到 Releases。
