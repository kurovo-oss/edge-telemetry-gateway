# EdgeLink：端—边协同高可靠数据采集终端与边缘网关系统

全栈纯 C 嵌入式工程项目，面向 **STM32F103ZET6（正点原子精英板）** 与 **Linux（WSL2 / Ubuntu）** 端—边协同场景。

- 需求规划：[PRD.md](./PRD.md)
- 技术设计：[DESIGN.md](./DESIGN.md)
- 开发进度：[TASKS.md](./TASKS.md)
- V2 进阶规划：[TODO.md](./TODO.md)

## 快速编译运行（Linux / WSL2）

```bash
cmake -S . -B build -DENABLE_SANITIZERS=ON
cmake --build build
./build/gateway_linux/edgelink_gateway
```
