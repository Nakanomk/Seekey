<div align="center">

# ⌨️ Seekey

**一个轻量的 Wayland 按键可视化工具。**

让最近的按键浮成一排小气泡，或让 Bongo Cat 在小键盘上跟着你敲。

<picture>
  <source media="(max-width: 600px)" srcset="docs/images/seekey-hero-mobile.webp">
  <img src="docs/images/seekey-hero.webp" width="100%" alt="四张壁纸的边角上，玻璃气泡分别显示 Shift、Ctrl + C、Ctrl + C x3 和 Hello world!；配色由 Matugen 从各自原图提取。">
</picture>

[![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)
![Language: C](https://img.shields.io/badge/Language-C-00599C.svg)
![Platform: Linux](https://img.shields.io/badge/Platform-Linux%20%2F%20Wayland-FCC624.svg)
![GTK4](https://img.shields.io/badge/GTK-4-7FE7FE.svg)
[![版本：v0.3.4](https://img.shields.io/badge/version-0.3.4-44cc11.svg)](https://github.com/Nakanomk/Seekey/releases/tag/v0.3.4)
<!-- ALL-CONTRIBUTORS-BADGE:START - Do not remove or modify this section -->
[![All Contributors](https://img.shields.io/badge/all_contributors-3-orange.svg?style=flat-square)](#contributors-)
<!-- ALL-CONTRIBUTORS-BADGE:END -->

**[English](README.md)** · **[简体中文](README.zh-CN.md)** · **[📖 Wiki](https://github.com/Nakanomk/Seekey/wiki/Home.zh-CN)**

</div>

---

## ✨ 这是什么？

看教程时，窗口突然挪了个位置，却不知道演示的人按了哪几个键？Seekey 把按键显示在
Wayland 桌面的底边。点击能穿过浮层，键盘焦点也留在原来的应用。喜欢猫的话，
可以换成 Bongo Cat；你按住哪个键，它的爪子就落在小键盘的相应位置。

> 录屏前想先看看效果？打开设置，预览里跑的是样例输入。挑配色、调大小，
> 不用把自己的按键显示出来。

---

## 🚀 快速上手

Arch Linux 用户可从 AUR 选择 [seekey](https://aur.archlinux.org/packages/seekey)（稳定版）
或 [seekey-git](https://aur.archlinux.org/packages/seekey-git)（跟随 `main`）。
安装后运行 `seekey --xdg --config-gui` 即可预览。

想**不安装就试用**？下载并解压 [v0.3.4 源码](https://github.com/Nakanomk/Seekey/releases/tag/v0.3.4)，
装好[编译依赖](https://github.com/Nakanomk/Seekey/wiki/Build-from-Source.zh-CN)后，在源码目录运行：

```sh
make
./seekey --config seekey.ini.example --validate-config
./seekey --xdg --config-gui
```

图形菜单优先用 fuzzel ≥ 1.11，不可用时改用内置 GTK 菜单。习惯终端的话，把
`--config-gui` 换成 `--config-tui`。如果真实浮层已经运行，编辑器会保留它，
不再显示第二个预览；一般外观修改要保存并重启浮层才生效。

准备好展示真实输入时，从桌面会话运行 `./seekey --xdg`。桌面入口同样使用 `--xdg`。
不传它时，Seekey 读取工作目录已有的 `seekey.ini`，没有就用内置默认值；
显式传入的 `--config PATH` 优先级最高。想自己写配置，可以从[示例 INI](seekey.ini.example) 开始。

> **预览有气泡，真实按键却不显示？** 系统须允许读取设备，login1 也须确认同一用户在
> 该席位上的本地会话处于活动、未锁定状态。安装器不授予设备权限。使用 `niri-session`
> 等 systemd 用户服务启动时，如果进程没有直属登录会话，Seekey 可向 login1 核实
> 该用户的 Wayland 显示会话。同一用户同时登录多个席位时，这种启动方式会暂停采集。
> 无需手动移动 cgroup，单独设置 `XDG_SESSION_ID` 也不能授权。

---

## 🌟 亮点

| 想试试什么？ | 屏幕上会看到什么 |
|---|---|
| 把点击也录进去 | `--show-mouse` 显示鼠标按键、触控板轻点和滚动。上滑、下滑只显示方向，不计次数。只是移动指针不会产生气泡。 |
| 换成猫爪 | `--visual-mode bongocat` 在 105 个固定的美式键位上标出按住的键，键帽字样不跟随布局或输入法。 |
| 让气泡跟随桌面配色 | 可以选主题，也可以直接用 Matugen 原生 JSON。动态主题或 `@matugen:` 颜色会随有效调色板更新；更新失败则保留上一份配色。 |
| 调整胶囊轮廓 | `key-radius=auto` 是胶囊，数值 `0` 到 `80` 只改平面圆角。`swap-accent-edge` 交换填充与描边，也改变玻璃色调；继承的字色随对比度调整，手动指定的字色不变。 |
| 显示媒体键 | Fn 图标取决于 Linux 上报的动作，例如音量或亮度。普通 F2 还是 F2；固件没有上报的动作就不会显示。 |

**平面还是玻璃？** layer-shell 负责把气泡固定在屏幕边缘。不支持时，`auto` 会用普通窗口，
由桌面决定位置。原版 niri 显示平面气泡；只有[可选的 niri 补丁](contrib/niri/README.md)
能折射 layer-shell 气泡下面的场景。合成器只接收几何、颜色和透明度，**不接收按键标签**，
也不会把像素传回 Seekey。打开高对比度或节能模式、关闭光学效果、渲染预算用尽时，同样使用平面气泡。

### 决定让观众看到什么

`typing-display=full` 是默认值，会显示输入的字符。`masked` 每段打字只显示一个固定标签，
不显示字数；`off` 隐藏这些字符键。后两种模式连 `Ctrl+A` 中的 `A` 也会保护，调试输出和
猫爪高亮同样如此。`Ctrl+F2` 这类非文字快捷键仍可显示。

编辑器可以实时收紧隐私；写盘成功**不等于**真实浮层已确认生效。放宽隐私必须重启浮层。
真实浮层及其控制命令要求 `XDG_RUNTIME_DIR` 归当前用户所有，且仅本人可访问。

失去授权时，Seekey 关闭自己的设备句柄，清空排队的输入、屏幕上的记录和猫的按住状态。
无法监视设备权限时会暂停采集；队列溢出时会丢弃积压，不会补播旧按键。它不能识别密码框，
也不知道桌面没有向 login1 报告的锁屏。**完全不能暴露活动时，请停止浮层。**

---

## 📦 安装

已安装 AUR 包时，请用包管理器升级或卸载。选择源码安装时，在源码目录运行
`./install.sh`，即可编译并安装到 `~/.local`，同时添加桌面入口。
要装到 `/usr/local`，用 `--system`；要卸载，用 `--uninstall`（系统安装须同时加 `--system`）。
即使是用户安装，补装依赖或清理旧规则也可能需要 sudo。[安装脚本](install.sh)**不会**
授予设备 ACL、安装输入规则、修改用户组或替换 niri。

### 从 v0.3.2 或更早版本升级

1. **检查两处规则目录。** 旧版 `70-seekey-input.rules` 给**所有输入事件设备**请求
   `uaccess`，授权不专属于 Seekey。更早的版本使用 `99-seekey.rules` 和 `input` 组。
   当前脚本在安装或卸载时，只移除 `/etc/udev/rules.d/` 下内容与已知原版完全一致的副本，
   不动自定义文件、符号链接或用户组。`--no-input` 连这项检查也会跳过，已有规则会保留。
2. **软件包的副本交给包管理器。** 如果 `/usr/lib/udev/rules.d/` 下有旧规则，
   请升级到不再附带该规则的软件包，或卸载旧包。自定义规则请与管理员逐项核对。
3. **移除所有旧规则后，重启系统。** 删除规则不会清除设备上已有的 ACL；重新加载 udev，
   甚至移除 ACL，都不能关闭其他进程已经打开的输入设备句柄。重启会关闭旧句柄，并按当前策略
   重建设备。其他系统规则或 `input` 组仍可能授予访问权限，不要批量清除无关 ACL 或组成员。

---

## 📚 接下来去哪

| 我想…… | 从这里开始 |
|---|---|
| 在桌面上用起来 | [从源码编译](https://github.com/Nakanomk/Seekey/wiki/Build-from-Source.zh-CN) · [窗口位置](https://github.com/Nakanomk/Seekey/wiki/Window-Position.zh-CN) · [合成器兼容性](https://github.com/Nakanomk/Seekey/wiki/Compositor-Compatibility.zh-CN) |
| 改一个设置 | [示例 INI](seekey.ini.example) · [配置项参考](https://github.com/Nakanomk/Seekey/wiki/Configuration-Reference.zh-CN) · [图形菜单](https://github.com/Nakanomk/Seekey/wiki/GUI-Editor.zh-CN) · [终端编辑器](https://github.com/Nakanomk/Seekey/wiki/TUI-Editor.zh-CN) |
| 换个样子 | [主题与图标](https://github.com/Nakanomk/Seekey/wiki/Themes-and-Icons.zh-CN) · [Matugen](https://github.com/Nakanomk/Seekey/wiki/Matugen-Integration.zh-CN) · [niri 上的 StackLife](https://github.com/Nakanomk/Seekey/wiki/StackLife-on-niri.zh-CN) |
| 参与开发 | [架构](https://github.com/Nakanomk/Seekey/wiki/Architecture.zh-CN) · [测试](https://github.com/Nakanomk/Seekey/wiki/Testing.zh-CN) · [翻译](https://github.com/Nakanomk/Seekey/wiki/Translations.zh-CN) |

`make check` 在独立的显示和总线环境中运行 C 和 GTK 测试（需要 Xvfb、`xauth`
和 `dbus-run-session`）。`make check-all` 还会测试两个安装器（另需 Python、Cargo
和可用的 bubblewrap 用户命名空间）。有已打补丁的 niri 时，可用
`make check-optics NIRI=/path/to/patched/niri` 运行[像素测试](contrib/niri/README.md#isolated-pixel-test)。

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

头图用合成按键演示气泡，只取四张东方壁纸各自最外侧的一角，不展示人物或完整构图。原画不属于 Seekey 的 MIT 授权范围。

</div>
