<div align="center">

# ⌨️ Seekey

**一个轻量的 Wayland 按键可视化工具。**

把最近的按键显示成悬浮气泡，或驱动屏幕底部的 Bongo Cat——一眼看清
键盘活动，又不会打断你的节奏。

![image-20260627131530605](https://img.nkns.cc/2026/06/0de85ce2c0f23714d6743a3e4696fbca.png)

[![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)
![Language: C](https://img.shields.io/badge/Language-C-00599C.svg)
![Platform: Linux](https://img.shields.io/badge/Platform-Linux%20%2F%20Wayland-FCC624.svg)
![GTK4](https://img.shields.io/badge/GTK-4-7FE7FE.svg)
![Version](https://img.shields.io/badge/version-0.3.1-44cc11.svg)
<!-- ALL-CONTRIBUTORS-BADGE:START - Do not remove or modify this section -->
[![All Contributors](https://img.shields.io/badge/all_contributors-3-orange.svg?style=flat-square)](#contributors-)
<!-- ALL-CONTRIBUTORS-BADGE:END -->

**[English](README.md)** · **[简体中文](README.zh-CN.md)** · **[📖 Wiki](https://github.com/Nakanomk/Seekey/wiki/Home.zh-CN)**

</div>

---

## Seekey 显示什么

录屏或现场演示时，Seekey 可以在不抢键盘焦点的情况下显示最近的快捷键。气泡可以加上点击和滚动；不想显示文字时，也可以让 Bongo Cat 在屏幕上按键。

**版本范围**：本页和 Wiki 介绍当前 `main`。最新正式版是 [v0.3.1](https://github.com/Nakanomk/Seekey/releases/tag/v0.3.1)；稳定包不一定包含下文的功能。

## 安装或从源码运行

**普通安装。** Arch 用户可从 AUR 选择 `seekey`（正式版）或 `seekey-git`（构建 `main`）。也可在克隆的 Seekey 仓库中运行：

```sh
./install.sh
```

默认将程序安装到 `~/.local/bin`；安装缺少的依赖或写入系统 udev 规则仍可能需要 sudo。普通安装**不会**安装或替换 niri。桌面入口使用 `--xdg`，首次打开可以选择以后进入设置还是直接显示浮层。

**只编译，不安装。** 装好[编译依赖](https://github.com/Nakanomk/Seekey/wiki/Build-from-Source.zh-CN) 后，在源码目录运行：

```sh
make
./seekey --config seekey.ini.example --validate-config
./seekey --xdg --config-gui
```

终端编辑器用 `--config-tui`。`--config PATH` 优先于 `--xdg`；两者都不传时，只读取工作目录中已有的 `seekey.ini`，否则使用内置默认值。安装后用 `seekey --xdg` 启动浮层，即可与桌面菜单共用配置。

## 当前 main 的功能

- **气泡与猫。** `--show-mouse` 在气泡中加入鼠标按键、触控板轻点和滚动，不显示指针移动。`--visual-mode bongocat` 在固定 US 字样的 105 键键盘上显示按住的键。[配置指南](https://github.com/Nakanomk/Seekey/wiki/Configuration.zh-CN) 解释输入合并、猫爪选择与内置键位映射的限制。
- **胶囊配色与轮廓。** `swap-accent-edge` 交换填充与描边，也会改变玻璃色调。普通气泡和占位气泡分别按各自的填充选字色：对比足够时保留主题字色，否则用浅字或深字。可用 `foreground` 和 `placeholder-foreground` 分别固定字色。平面和光学气泡默认都是 `key-radius=auto`；数值 `0` 到 `80` 只改平面圆角。
- **可选的 StackLife 材质。** 只有补丁 niri 能在 layer-shell 气泡后折射已合成的实际场景。Seekey 只提交几何、颜色和透明度，不传按键标签，也收不到像素。[niri 上的 StackLife 光学材质](https://github.com/Nakanomk/Seekey/wiki/StackLife-on-niri.zh-CN) 说明如何安装、跟随更新或切回发行版启动路径。
- **配色与动作图标。** Matugen 原生 JSON 不需要模板。动态主题和 `@matugen:` 引用会实时使用有效的新调色板，更新失败则保留上一份颜色。Fn 快捷键按 Linux 上报的实际动作（如亮度调节）显示，不按 F 键编号猜测。
- **编辑器。** 图形菜单使用 fuzzel ≥ 1.11，或回退到内置 GTK 后端。未保存的外观在不读取输入设备的合成预览中显示；若已有真实浮层，则保留真实浮层，不用未保存的设置重绘它。一般外观修改在重启浮层后生效。

## 隐私与桌面兼容

有设备权限，**不等于获准采集**。Seekey 还要通过 login1（systemd-logind 或 elogind）确认本地会话属于同一用户、活动且未锁定，并核对设备席位。失去授权时关闭读取设备，清空队列、屏上内容和猫的按住状态。优先使用活动会话的 `uaccess`；持久 `input` 组权限会让其他程序也能读取设备，而且不能绕过 Seekey 的校验。

`typing-display` 默认是 `full`。`masked` 对每段打字只显示固定标签，不显示字数；`off` 隐藏普通字符，不隐藏明确快捷键或非文字动作。保护也覆盖产生字符的 AltGr／含义不明的 Ctrl+Alt、ISO 和小键盘字符、调试输出及猫爪高亮。编辑器可实时收紧隐私，但写盘和收到运行中浮层的确认是两件事；要放宽须重启。**完全不能暴露活动时，请停止浮层**：Seekey 不能识别密码框，也不能识别桌面未向 login1 报告的锁屏。

layer-shell 定位与 StackLife 光学能力是两回事。KWin Wayland 可以支持 layer-shell；普通 niri 仍然显示平面材质。没有 layer-shell 时，`auto` 使用普通窗口，位置受桌面规则约束。高对比度、节能或关闭光学效果时也保留平面气泡。

## Wiki 导航

- **安装：**[安装指南](https://github.com/Nakanomk/Seekey/wiki/Installation.zh-CN) · [从源码编译](https://github.com/Nakanomk/Seekey/wiki/Build-from-Source.zh-CN) · [自启动](https://github.com/Nakanomk/Seekey/wiki/Autostart.zh-CN)
- **配置：**[使用指南](https://github.com/Nakanomk/Seekey/wiki/Configuration.zh-CN) · [字段参考](https://github.com/Nakanomk/Seekey/wiki/Configuration-Reference.zh-CN) · [GUI](https://github.com/Nakanomk/Seekey/wiki/GUI-Editor.zh-CN) · [TUI](https://github.com/Nakanomk/Seekey/wiki/TUI-Editor.zh-CN)
- **外观：**[主题与图标](https://github.com/Nakanomk/Seekey/wiki/Themes-and-Icons.zh-CN) · [Matugen](https://github.com/Nakanomk/Seekey/wiki/Matugen-Integration.zh-CN) · [niri 上的 StackLife](https://github.com/Nakanomk/Seekey/wiki/StackLife-on-niri.zh-CN)
- **桌面：**[合成器兼容性](https://github.com/Nakanomk/Seekey/wiki/Compositor-Compatibility.zh-CN) · [窗口位置](https://github.com/Nakanomk/Seekey/wiki/Window-Position.zh-CN) · [问题排查](https://github.com/Nakanomk/Seekey/wiki/Troubleshooting.zh-CN)
- **参与开发：**[架构](https://github.com/Nakanomk/Seekey/wiki/Architecture.zh-CN) · [测试](https://github.com/Nakanomk/Seekey/wiki/Testing.zh-CN) · [翻译](https://github.com/Nakanomk/Seekey/wiki/Translations.zh-CN)

---

<a id="contributors-"></a>

## 贡献者

感谢贡献代码、文档、问题报告和修复方案的每个人。项目使用
[All Contributors](https://allcontributors.org/) 记录 Git 提交统计之外的贡献；
下方图标链接到对应贡献。

<!-- ALL-CONTRIBUTORS-LIST:START - Do not remove or modify this section -->
<!-- prettier-ignore-start -->
<!-- markdownlint-disable -->
<table>
  <tbody>
    <tr>
      <td align="center" valign="top" width="14.28%"><a href="https://github.com/Nakanomk"><img src="https://avatars.githubusercontent.com/u/56832666?v=4&size=100" width="100px" height="100px" alt="Nakanosan"/><br /><sub><b>Nakanosan</b></sub></a><br /><a href="https://github.com/Nakanomk/Seekey/commits?author=Nakanomk" title="Code">💻</a> <a href="https://github.com/Nakanomk/Seekey/commits?author=Nakanomk" title="Documentation">📖</a></td>
      <td align="center" valign="top" width="14.28%"><a href="https://github.com/fzhnf"><img src="https://avatars.githubusercontent.com/u/93417786?v=4&size=100" width="100px" height="100px" alt="Tima Gutmensch"/><br /><sub><b>Tima Gutmensch</b></sub></a><br /><a href="https://github.com/Nakanomk/Seekey/pull/1" title="Code">💻</a></td>
      <td align="center" valign="top" width="14.28%"><a href="https://github.com/reivigloss9"><img src="https://avatars.githubusercontent.com/u/189671960?v=4&size=100" width="100px" height="100px" alt="reivigloss9"/><br /><sub><b>reivigloss9</b></sub></a><br /><a href="https://github.com/Nakanomk/Seekey/discussions/2" title="Bug reports">🐛</a> <a href="https://github.com/Nakanomk/Seekey/discussions/2" title="Code">💻</a></td>
    </tr>
  </tbody>
</table>

<!-- markdownlint-restore -->
<!-- prettier-ignore-end -->

<!-- ALL-CONTRIBUTORS-LIST:END -->

维护者修改 `.all-contributorsrc` 后，可运行
`npx --yes --package=@all-contributors/cli@7.1.0 all-contributors generate`
同步生成中英文名单。只有维护名单时需要 Node.js，Seekey 的构建和运行不依赖它。

---

<div align="center">

## 📄 许可证

Seekey 本体使用 [MIT 许可证](LICENSE)。[Bongo Cat 素材](data/bongocat/SOURCE.json) 有[单独的 MIT 声明](data/bongocat/LICENSE-MIT)；[可选合成器移植](contrib/niri/README.md) 保留其[各自的许可与来源](contrib/niri/licenses/)。

</div>
