# ImageDemo

- 对应源码：`samples/ImageDemo.cpp`
- 编译目标：`ImageDemo`（窗口 1920×1440）
- 拆分说明：批渲染统计验收 / 帧数限制 / 场景 dump 等调试能力已拆分至 [DebugDemo.md](DebugDemo.md)

## Demo 用途

`MRImage` 图片组件能力展示，五张卡片集中展示（一张卡片同时展示多个功能点）：

| 卡片 | 能力 | 关键 API |
|---|---|---|
| 圆角阶梯 × 图片墙合批 | 15 张同纹理图片：圆角 0→56 阶梯 + alpha 呼吸动画仍合并为 1 个 SSBO 批次 | `MRImage::setRounding` + `Material::setFloat("alpha")` + `Tween` |
| 纹理集与 UV 裁剪 | 图集按名取 region 并叠加圆角；取源图子区域放大（放大镜） | `MRImage::setTexture(atlas, name)` / `setScissor` |
| 程序化纹理与阴影 | CPU 生成 RGBA 直接上屏；Shadow 柔光 / spread / 偏移投影 | `Texture::setTextureData` + `Shadow` 组件 |
| 九宫格拉伸 | toast 切图（`bg_toast.png`，边框 8px）：静态拉伸 / 宽度动画 / 图集 split 自动启用 / 14×14 退化压缩 / 空心（中心区关闭） | `setPatchMargins` / `setPatchDrawCenter` |
| 九宫格平铺 | TILE / TILE_FIT 横纵轴独立设置与双轴平铺 | `setPatchAxisMode` |

## 运行方式

```bash
cmake --build build --target ImageDemo --parallel 8
./build/ImageDemo.exe
```

## 示例做了什么

1. **圆角阶梯 × 图片墙合批**：15 张 `brickwall` 图片 5 列排布，`setRounding` 以
   14px 步进从 0 递增——圆角由 `image_normal` shader 在片元阶段裁剪
   （`geomAttr.z`），改一个参数即得任意圆角；同一批图片由单个 `Tween` 按
   相位驱动 `setFloat("alpha")` 做波浪呼吸——alpha 是 SSBO 每实例属性，
   动画不破坏合批，15 张图仍是 1 个批次。
2. **纹理集与 UV 裁剪**：左侧三个图集 region（`atlas_speed.atlas`，.basis 页）
   按名显示并叠加圆角阶梯；右侧 `setScissor` 取 `car.png` 中心 25% 区域放大
   显示。注意 `setImageUrl` 在首次渲染该纹理时才同步解码，加载完成前
   `getWidth()/getHeight()` 返回 0，直接计算 UV 会得到 NaN（画面变黑）。
   正确做法是订阅 `Texture::onLoaded()` 事件，尺寸就绪后再应用依赖尺寸的逻辑。
3. **程序化纹理与阴影**：CPU 生成 256×256 RGBA（渐变 + 棋盘 + 圆环）经
   `setTextureData` 直接上屏；三张图分别挂 `Shadow` 展示柔光（blur 24）、
   spread 4 外扩柔光与偏移 (12,12) 彩色投影——SDF 圆角软阴影走普通通道、
   outer-only 裁剪，可直接投在卡片上且不污染属主。
4. **九宫格拉伸**：`assets/textures/bg_toast.png`（436×120 描边切图）边框 8px，
   一张小图适配任意尺寸：静态拉伸 330×92、`Tween` 驱动的宽度动画
   160→380（尺寸变化只更新 `displaySize` uniform，零几何重建、零参数重算）、
   图集路径自动启用（`nine_patch/bg_toast.atlas` 帧带 `split: 8,8,8,8`，
   `setTexture(atlas, name)` 读 split 自动开启九宫格，与手动 API 显示一致）、
   14×14 退化（控件小于边框之和时四角等比压缩，不裁切）、空心
   （`setPatchDrawCenter(false)`，中心区丢弃）。切图描边为浅色，卡片内垫了
   深色 `MRColor` 面板保证边框可见——深色/浅色底展示九宫格时同理。
5. **九宫格平铺**：程序化圆点切图（48×48，边框 12px，圆点周期 24px）展示
   五种模式：横向 TILE / 纵向 TILE / 横向 TILE_FIT / 双轴 TILE / 双轴
   TILE_FIT——边区与中心区按源尺寸重复平铺，圆点重复周期即平铺周期；
   TILE_FIT 份数取整、不出现截断；四角纯色确认任何模式下四角不变形。

## 相关组件

### `MRImage`
- 图片组件：`setTexture(Texture)` / `setTexture(TextureAtlas, name)` 换图，
  `setRounding` shader 圆角，`setScissor` UV 裁剪；尺寸变化自动同步
  `displaySize` 到材质并触发重绘。
- 九宫格：`setPatchMargins(left, top, right, bottom)`（源图像素，全 0 关闭）、
  `setPatchAxisMode`（STRETCH / TILE / TILE_FIT，横纵轴独立）、
  `setPatchDrawCenter`、`getPatchMinimumSize()`。实现为 `image_nine_patch`
  shader 片元侧 UV 重映射，控件保持单 quad，平铺由着色器内取模完成，
  不依赖 wrap mode；设计见
  [NINE_PATCH_TEXTURE_PROPOSAL](../road_map/NINE_PATCH_TEXTURE_PROPOSAL.md)。

### `Shadow`
- SDF 圆角软阴影组件：复用属主的 MeshFilter/Transform，`shadow` shader 以
  圆角矩形 SDF 解析求值（无纹理、无 FBO）。
- 参数：`setShadowOffset`（默认零偏移柔光）、`setShadowBlur`（衰减宽度）、
  `setShadowSpread`（扩展/收缩）、`setShadowColor`（默认黑 50%）、
  `setShadowRounding`（默认跟随属主材质的 rounding）。

### `Texture::onLoaded`
- 文件加载完成事件（`Observable<>`）：`setImageUrl` 的图片在首次渲染该纹理时
  同步解码，事件在解码成功、`getWidth()/getHeight()` 就绪后触发，回调运行在
  触发渲染的线程。`.basis` 图集与普通图片路径都会触发；
  `setTextureData` 等同步数据路径不触发。

### `Texture::setTextureData`
- 内存纹理入口：CPU RGBA 数据（可 `std::vector` 或裸指针）直接建纹理，
  适合程序化图案、调试可视化、动态生成内容。

### 合批要点
- 同一 shader + 兼容管线状态 + 同纹理集合的组件合并为一个 SSBO 批次；
  `alpha / rounding / displaySize / model / 九宫格参数` 均为每实例数据，
  改它们不动批次。九宫格图片与普通图片 shader 名不同，交错时各成批次。
- 批渲染统计与验收工具见 [DebugDemo.md](DebugDemo.md)；
  九宫格批次验收场景：`DebugDemo --nine-patch`（64 张参数各异的九宫格图片
  → 1 个 SSBO 批次 / 1 次 draw call）。
