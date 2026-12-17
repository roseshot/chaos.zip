#include "ui/render_resources.hpp"
namespace chaoszip::ui {
void RenderResources::initialize(UINT windowDpi) noexcept {
    change_dpi(windowDpi);
    if (!factory)
        D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory.GetAddressOf());
    if (!write)
        DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                            reinterpret_cast<IUnknown**>(write.GetAddressOf()));
}
void RenderResources::change_dpi(UINT windowDpi) noexcept {
    dpi = windowDpi ? windowDpi : 96;
    discard_targets();
}
void RenderResources::discard_targets() noexcept {
    dcTarget.Reset();
    target.Reset();
}
}
