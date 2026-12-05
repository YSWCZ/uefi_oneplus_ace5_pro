# Ace 5 Pro（hummer / PKR110）UEFI 中文启动菜单

这是 [2426120557/uefi_oneplus_ace5_pro](https://github.com/2426120557/uefi_oneplus_ace5_pro)
在 `4401adf` 上的分支，做了两件事：

1. 修掉 `PlatformBootOptions.c` 里缺失的 `mHummerLinuxBootGuid`（否则 Linux 启动项编不过）。
2. 把 UniXNU 启动菜单汉化，并提供一条命令出成品镜像的构建脚本 + CI。

镜像已在本机真机验证：`fastboot boot` 能进 UniXNU 菜单，音量键可移动高亮，菜单内重启可用。

## 关键约束：必须是 boot header v4

这台手机的 ABL **只接受 v4**。用 `header_version = 0` 打包出来的镜像，`fastboot boot`
会一直停在 `FASTBOOT MODE` 画面，既不报错也不启动——这是本项目最容易踩的坑。
`scripts/build-hummer.sh` 固定按 v4 打包，`scripts/verify-hummer.py` 也会拦住非 v4 的镜像。

## 构建

```sh
sudo apt install clang lld llvm iasl nasm uuid-dev build-essential python3-pil
sh scripts/build-hummer.sh          # 产物：out/hummer.img、out/HUMMER_UEFI.fd
```

脚本做的事：

- 按宿主机架构取 Project Mu 的预编译 BaseTools（`v2026080000.0.0-rc0`，校验 sha256）；
- 拉取固定的 UniXNU（`3471aa3`）与 DarwinBoot（`5243c68`），放进工作区并打
  `patches/unixnu-zh-menu.patch`；
- 编 `HUMMER_UEFI.fd`（0x300000，基址 `0xA7100000`）、编 BootShim；
- 按 `gzip(BootShim + FD) + DTB` 做 kernel、`Resources/ramdisk` 做 ramdisk，打成 v4 镜像；
- 校验镜像与本次构建的 FD/DTB/BootShim 逐字节一致，并打印 sha256。

构建时间戳默认取当前 commit 时间，所以仅改文档的提交也会让哈希变化。要复现真机验证过的那一版：

```sh
SOURCE_DATE_EPOCH=1795622202 sh scripts/build-hummer.sh
# IMG_SHA256=7843178348029498e55653be91725443c813bf3a8c65623f9df885586d91cdbc
# FD_SHA256=abd6eb3ed17b4554137edf76fd5978e8b20c08464e3766de4ae8b669fcf6822c
```

这条复现依赖 clang 大版本与 BaseTools 版本：本机（clang 21 + 上面的 BaseTools）复现出
`7843…cdbc`；GitHub Actions 用的是 Ubuntu 24.04 自带的 clang 18，产物结构相同、但字节不同
（`a4da2c5c…`），CI 产物只经过 `scripts/verify-hummer.py` 的结构校验，未做真机启动验证。

## 测试

```sh
fastboot boot out/hummer.img        # 只 boot，不 flash
```

判据：屏幕出现 UniXNU 菜单（logo、条目、底部提示均为中文），音量键可移动高亮。
停在 `FASTBOOT MODE` 说明引导器没接受镜像，先看是不是 v4 header。

## 汉化改了什么

`patches/unixnu-zh-menu.patch`（全部在 `UniXNUPkg/Library/UniXNULib/`）：

- `FontCjk.c`（新增）：界面用到的 129 个汉字，16×16 点阵，双宽。字表由手机自带的
  Noto Sans CJK SC 生成，不是拉一个完整字库进来。
- `Internal.h`：宽字形声明与 `UniXNUUiTextWidth`。
- `Ui.c`：`DrawText` 支持双宽字形；居中、截断（`FitTextWidth`）、换行（`WrapText`）
  原来都按「字符数 × 8 像素」算，中文会溢出，改成按实际像素宽度。
- `Menu.c`、`Main.c`：倒计时、按键提示、确认/取消/返回、状态行改中文。

## 已知限制

- `[ui] theme = "oc-like"` 那套像素字体主题仍是英文；默认主题已汉化。
- 启动项名字来自 payload 的 `unixnu.toml`，字表只覆盖常用词；生僻字显示为 `?`，
  往 `FontCjk.c` 加条目即可。
- 本分支只验证了「UEFI 能起来 + 菜单可用」，XNU / Linux / Windows 的启动链未在此分支验证。
