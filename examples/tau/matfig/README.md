# matfig

矩阵乘法示意图绘制器：Mulang + gui.imgui 的独立 Tau 项目。左侧面板调节形状
（M、K、N）与高亮行列（i、j），可播放内积求和的 k 扫描动画；画布绘制
C = A × B 示意图——A 的第 i 行、B 的第 j 列与 C 的目标格高亮，下方给出点积
展开式。同一几何可导出独立 MetaPost 源码（右侧面板预览源码，`export .mp`
或按 `e` 写文件，`mpost matfig.mp` 得到 EPS）。

```bash
bin/tau run --manifest-path examples/tau/matfig/tau.toml
```

交互：`空格` 播放/暂停 k 扫描，`e` 导出 MetaPost 到路径输入框指定的文件，
`Esc` 退出。数值单元格显示确定性的示例值；关闭 "numeric values" 后显示
a/b/c 符号形式。`MATFIG_FRAMES` / `MATFIG_SCREENSHOT` / `MATFIG_EXPORT`
驱动无头验证。

生成器与画布共享同一套几何与高亮判定（`cell_role`），导出的 .mp 与屏幕图形
一致；颜色以 0..1 RGB 写入 `withcolor`，括号与网格为纯 path 绘制，不依赖
TeX（字符串 label 使用默认字体）。
