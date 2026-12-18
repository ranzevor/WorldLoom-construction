# WorldLoom-construction

**建造空间 · 1.0.0**

建造空间的规则、对象与交互。运行模块提供建造逻辑与玩家入口，工作台模块提供创作操作。

Construction rules, player interactions and authoring tools.

**开发中 · Development snapshot**

清单版本用于依赖解析。正式版将在验收完成后发布。The manifest version identifies the dependency. Formal release is pending acceptance.

[接口与版本](extension.json) · [构建入口](CMakeLists.txt) · [平台与 SDK](https://github.com/ranzevor/WorldLoom)

## 构建与安装 · Build and install

先按[平台构建指南](https://github.com/ranzevor/WorldLoom/blob/main/docs/BUILD.md)安装 SDK。使用与宿主匹配的 C++20 工具链、架构和运行库。将 CMake 的 `CMAKE_PREFIX_PATH` 指向安装前缀。下列命令从本仓库根目录运行，`prefix` 为 SDK 安装前缀，`build` 为单独的构建目录。

Install the platform SDK first. Use the same C++ toolchain and ABI as the host. Set `prefix` to your SDK installation and `build` to a separate build directory.

```sh
cmake -S . -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="$prefix" -DWORLDLOOM_EXTENSION_CATALOG="$prefix/bin/extensions"
cmake --build "$build" --parallel 1
cmake --install "$build" --prefix "$prefix"
```

在作品的 `native_extensions` 中声明 `construction@1.0.0` 对应的标识和版本。宿主从安装前缀的 `bin/extensions` 目录动态加载。

```json
{"native_extensions":[{"id":"construction","version":"1.0.0"}]}
```

## 许可与反馈

[Apache-2.0](LICENSE) 适用于软件，原创 Markdown 使用 [CC BY 4.0](LICENSES/CC-BY-4.0.txt)，署名为 Ranzevor。详见 [NOTICE](NOTICE) 和[许可范围](LICENSES/FILE-MAP.md)。敏感问题通过[私密报告入口](https://github.com/ranzevor/WorldLoom-construction/security/advisories/new)提交。
