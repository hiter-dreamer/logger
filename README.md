# mini_logger

## 使用 vcpkg manifest 模式

本项目现在通过 `vcpkg.json` 管理第三方依赖，当前包含 `fmt`、`zlib`、`zstd`，不再从 `third_party` 参与构建。

## 命名约定

- 类型名使用 `PascalCase`
- 成员函数使用 `PascalCase`
- 成员变量使用尾下划线风格，例如 `scheduled_tasks_`
- 私有辅助函数也保持普通函数命名，不额外追加下划线，例如 `RunLoop`、`ScheduleTask`

配置前请确保 `CMAKE_TOOLCHAIN_FILE` 指向 `vcpkg` 的 toolchain，例如：

```bash
cmake -S . -B build \
  -DCMAKE_TOOLCHAIN_FILE=../vcpkg/scripts/buildsystems/vcpkg.cmake
```

如果你的 `vcpkg` 不在 `../vcpkg`，改成你本机实际路径即可。

随后正常构建：

```bash
cmake --build build
```

首次配置时，`vcpkg` 会根据 `vcpkg.json` 自动安装所需依赖。
