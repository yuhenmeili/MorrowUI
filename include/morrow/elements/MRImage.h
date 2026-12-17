//
// Created by lance on 2023/5/11.
//

#ifndef MORROW_IMAGE3D_H
#define MORROW_IMAGE3D_H

#include <string>
#include "morrow/Texture.h"
#include "morrow/atlas/TextureAtlas.h"
#include "morrow/base/UIWidget.h"

namespace morrow {
class MRImage;
using MRImageSharedPtr = std::shared_ptr<MRImage>;

/// 九宫格单轴缩放模式（横纵轴独立设置）。
enum class NinePatchAxisMode : int { STRETCH = 0, TILE = 1, TILE_FIT = 2 };

/// 支持普通纹理、图集区域、圆角、裁剪和九宫格缩放的图片组件。
class MRImage : public UIWidget {
public:
    /// 创建一个图片组件。
    static MRImageSharedPtr create();

    /// 销毁图片组件。
    virtual ~MRImage() = default;

    /// 设置图片圆角大小。
    void setRounding(float rounding);

    /// 设置图片裁剪区域。
    void setScissor(float x, float y, float width, float height);

    /// 设置图片使用的普通纹理。
    void setTexture(TextureSharedPtr texture);

    /// 设置图片使用的纹理图集及其中的区域名称。
    void setTexture(TextureAtlasSharedPtr texture, const std::string& textureName);

    /// 九宫格：设置四条边框宽度（源图像素，顺序 left, top, right, bottom）。
    /// 全 0 关闭九宫格，回到普通图片路径。控件尺寸小于边框之和时四角等比压缩，
    /// 不裁切；尺寸变化不需要重新设置（绘制侧宽度由着色器按控件尺寸推导）。
    void setPatchMargins(float left, float top, float right, float bottom);

    /// 九宫格：设置横 / 纵轴缩放模式（拉伸 / 平铺 / 整数平铺）。
    void setPatchAxisMode(NinePatchAxisMode horizontal, NinePatchAxisMode vertical);

    /// 九宫格：是否绘制中心区（默认绘制；关闭用于"空心"背景）。
    void setPatchDrawCenter(bool drawCenter);

    /// 九宫格：四角不变形所需的控件最小尺寸（左右边框之和, 上下边框之和）。
    Vector2 getPatchMinimumSize() const;

    /// 输出当前图片纹理的调试信息。
    void debugTexture() override;

    void update(FrameStateSharedPtr frameState) override;

private:
    MRImage();

    /// 九宫格边框 / 模式 / 开关已请求生效（边框不全为 0）。
    bool patchRequested() const;

    /// 脏标记置位时重算源区域像素尺寸与 UV 区域，并按结果切换 shader / layout。
    void recalcPatch();

    /// 读取源区域（整图 / setScissor 子区域 / 图集 region）的像素尺寸与 UV 矩形。
    /// 文件纹理先 prepare() 解码；尺寸不可得时保持 0（patch 视为不可用）。
    void computePatchSource();

    /// 按九宫格是否实际生效写参数并切换 shader 与 SSBO layout；
    /// 关闭时移除 patch* 参数，避免合并批参数绑定护栏告警（不变量 22）。
    void applyPatchMaterialState();

    TextureSharedPtr m_texture;
    TextureAtlasSharedPtr m_textureAtlas;
    TextureRegionSharedPtr m_atlasRegion;
    std::string m_atlasRegionName;

    float m_rounding = 0.0f;

    // ── 九宫格参数 ──
    Vector4 m_patchMargins;  ///< L, T, R, B（源图像素，用户原值）
    Vector4 m_patchMappedMargins;  ///< 翻转的图集区域交换上下 / 左右边框后的值
    NinePatchAxisMode m_patchAxisH = NinePatchAxisMode::STRETCH;
    NinePatchAxisMode m_patchAxisV = NinePatchAxisMode::STRETCH;
    bool m_patchDrawCenter = true;
    bool m_patchDirty = false;  ///< 需要重算源区域并写参数
    bool m_patchMissingLogged = false;  ///< 源尺寸不可得只告警一次
    float m_patchSourceWidth = 0.0f;
    float m_patchSourceHeight = 0.0f;
    Vector4 m_patchRegion = Vector4(0.0f, 0.0f, 1.0f, 1.0f);  ///< 源区域 UV（含翻转归一）
    float m_scissorX = 0.0f;
    float m_scissorY = 0.0f;
    float m_scissorWidth = 0.0f;
    float m_scissorHeight = 0.0f;
    bool m_hasScissor = false;
};
}
#endif //MORROW_IMAGE3D_H
