# LuaUI runtime experiment

Recoil still builds without a second Lua. For this opt-in build use the [pinned LuaJIT 2.1 source archive](https://codeload.github.com/LuaJIT/LuaJIT/tar.gz/b82d612fe6d4d9901e63cb9fb9d7ddd201b03180). The script verifies its SHA-256 before unpacking it. Run on Linux x86-64 with GCC, GNU make and, for a Windows target, the MinGW x86-64 POSIX toolchain.

```sh
bash tools/luajit/runtime.sh lua.tar.gz /tmp/luajit windows
```

Pass `-DLUAUI_LUAJIT_LIBRARY=/tmp/luajit/src/libluajit.a` to CMake. With the cross-build container the archive must be visible at the path **inside** the container. For Linux use `linux` as the last script argument. Include LuaJIT's COPYRIGHT file when packaging the resulting binary. No runtime downloads or DLLs are needed.

Set `LuaUIRuntime` before starting the engine.

* 0 uses the built-in interpreter (default).
* 1 uses LuaJIT with tracing off.
* 2 enables tracing.

The engine logs the actual mode at startup and the number of traces still resident at shutdown. Trace count confirms compilation. It cannot measure time spent in compiled code.

Use only with trusted test content. This is experimental. LuaJIT's numbers, formatting, iteration and debug behaviour differ. The configuration disables FFI. Only base/coroutine, table, string and math use LuaJIT libraries. The host initializes and hides compiler controls before loading scripts. Recoil handles file operations, network policy and debugging. Source loading uses text mode even in development mode.

The archive uses GC64 and a 200-byte debug source field to match the host. The small C object checks these assumptions and provides the host-only trace counter. Review the thread header, GC flags, debug record, pseudo-indices and ABI widths on any dependency update. Never point this build at a system Lua library.

To test, load the same match in each mode. Check LuaUI initialization, widget list, selection and orders, screen and world drawing, configuration, console errors, and `/luaui reload`. Load a same-version save across modes. Compare replay checksums and performance with a separate unmodified build. Rules, Gaia, parsers and the saved simulation stay on Recoil Lua.
