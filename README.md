# Minimal Shell (myshell)

一个用 C 实现的轻量级 Shell，支持：

- REPL：读取-执行-打印循环
- 外部命令执行（`execvp`）
- 管道（`|`）
- 重定向：`<`, `>`, `>>`, `2>`, `2>>`
- 后台执行：命令末尾 `&`
- 信号处理：
  - Shell 进程忽略 Ctrl-C 退出（自定义 SIGINT 处理），子进程恢复默认 SIGINT
  - `SIGCHLD` 回收子进程避免僵尸
- 内建命令：`cd`, `exit`

> 注意：本实现不包含作业控制（如 `fg/bg`、控制终端转移），也不做变量展开和复杂的通配。

## 构建

Linux, 需要 gcc：

```sh
make
```

会生成可执行文件 `./myshell`。

## 运行

```sh
./myshell
```

示例：

```sh
# 简单命令
ls -la

# 管道
cat /etc/passwd | grep bash | wc -l

# 重定向
echo hello > out.txt
cat < out.txt
ls not_exists 2> err.log

echo more >> out.txt

# 后台
sleep 5 &

# 内建
cd /tmp
pwd
exit
```

## 实现要点

- 解析器：
  - 支持引号（单引号/双引号）包裹参数；
  - 识别操作符：`|`, `<`, `>`, `>>`, `2>`, `2>>`, `&`；
  - `&` 只能出现在命令行末尾；
- 执行：
  - 多段管道创建 `pipe()` 链，逐段 `fork()`，按需 `dup2()`；
  - 前台等待：`waitpid()` 等待全部子进程；后台不等待；
- 信号：
  - Shell 安装 `SIGINT` 处理器，避免被 Ctrl-C 终止；
  - 子进程在 `fork()` 后恢复 `SIGINT` 默认处理；
  - `SIGCHLD` 中循环 `waitpid(-1, WNOHANG)` 回收结束的后台子进程；

## 已知限制与后续可扩展

- 不支持 `2>&1`、组合重定向以及无空格的 `2>file` 形式；
- 未实现作业列表、前后台切换、控制终端；
- 解析器未支持反斜杠转义、命令替换、环境变量展开；
- 需要更完备的错误信息与单元测试。

可选改进：

- 支持 `2>&1` 和 `&>`；
- 增加 `jobs`/`fg`/`bg`；
- 完善解析（转义、变量、通配）；
- 引入 `readline` 提供历史与编辑功能。
