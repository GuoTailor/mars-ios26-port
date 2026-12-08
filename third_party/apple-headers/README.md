# Apple 私有头文件兼容层

xnu-12377.121.6 的公开源码引用了 `CoreEntitlements/V2/` 与 `TrustCache/` 下的头文件，但 Apple 的开源 XNU 树没有随附它们（公开的 `EXTERNAL_HEADERS/CoreEntitlements` 只有平铺布局，且没有 `TrustCache`）。

本目录的文件取自 [oosexgang/hakios-xnu-kernel](https://github.com/oosexgang/hakios-xnu-kernel) 的 `include/external/`：

- `CoreEntitlements/V2/API.h`、`Kernel.h`：HakiOS 为 Darwin 26 / xnu-12377 写的兼容转发头，引用公开的平铺布局，并补充 V2 名称。
- `TrustCache/*.h`：libtrustcache 的接口头。
- `CodeSignature/Entitlements.h`：HakiOS 的替代头，仅定义 `bsd/net/necp_client.c`、`bsd/kern/kern_exec.c` 引用的 4 个 `kCSWebBrowser*` entitlement 字符串（Apple 的 CodeSignature 框架为闭源）。

用途：CI 构建时复制到 star 树的 `EXTERNAL_HEADERS/`，让 `libkern/amfi/amfi.h`、`bsd/kern/kern_trustcache.c`、`osfmk/vm/pmap_cs.h` 能通过编译。

许可与署名：原始文件来自 Apple 的 XNU / libtrustcache 体系，按 APSL 2.0（`LICENSE.APSL`）使用；HakiOS 的兼容层归其作者。本仓库只做构建期引用，不修改内容。
