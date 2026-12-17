#include "ui/presentation.hpp"
#include <shellapi.h>
#include <algorithm>
#include <utility>
namespace chaoszip::ui {
std::wstring cell_text(const State& s, size_t index, int column) {
    if (index >= s.workspace.active().rows.size())
        return {};
    const auto& row = s.workspace.active().rows[index];
    const Entry* e = row.index && *row.index < s.workspace.active().contents.entries().size()
                         ? &s.workspace.active().contents.entries()[*row.index]
                         : nullptr;
    switch (column) {
    case 0:
        return row.name;
    case 1:
        return e && !row.directory ? display::size_text(e->size, s.settings.values().size_units) : L"";
    case 2:
        return row.directory ? i18n::text(i18n::Text::folder) : i18n::text(i18n::Text::file);
    case 3:
        return e && !row.directory ? display::size_text(e->packed, s.settings.values().size_units) : L"";
    case 4:
        return e && e->encrypted ? i18n::text(i18n::Text::yes) : L"";
    default:
        return {};
    }
}
bool size_cell(const State& s, const NMITEMACTIVATE& click) {
    if (click.iItem < 0 || (click.iSubItem != 1 && click.iSubItem != 3))
        return false;
    const auto index = s.workspace.active().pageStart + static_cast<size_t>(click.iItem);
    return index < s.workspace.active().rows.size() && !s.workspace.active().rows[index].directory &&
           s.workspace.active().rows[index].index.has_value();
}
void update_size_headers(State& s) {
    const bool decimal = s.settings.values().size_units == display::UnitSystem::si;
    LVCOLUMNW column{};
    column.mask = LVCF_TEXT;
    column.pszText = const_cast<wchar_t*>(decimal ? i18n::text(i18n::Text::size_si) : i18n::text(i18n::Text::size_iec));
    ListView_SetColumn(s.window.list, 1, &column);
    column.pszText =
        const_cast<wchar_t*>(decimal ? i18n::text(i18n::Text::packed_si) : i18n::text(i18n::Text::packed_iec));
    ListView_SetColumn(s.window.list, 3, &column);
}
void toggle_size_units(State& s) {
    const bool saved = s.settings.toggle_size_units();
    update_size_headers(s);
    InvalidateRect(s.window.list, nullptr, TRUE);
    if (!saved)
        SetWindowTextW(s.window.status, i18n::text(i18n::Text::size_save_failed));
}
// Query only synthetic names and attributes, never archive-controlled paths
// or extracted files. The system owns the shared image list.
int shell_image(State& s, const wchar_t* name, DWORD attributes) {
    SHFILEINFOW info{};
    auto images = reinterpret_cast<HIMAGELIST>(SHGetFileInfoW(
        name, attributes, &info, sizeof(info), SHGFI_USEFILEATTRIBUTES | SHGFI_SYSICONINDEX | SHGFI_SMALLICON));
    if (!images)
        return -1;
    if (!s.icons.shellImages) {
        s.icons.shellImages = images;
        ListView_SetImageList(s.window.list, images, LVSIL_SMALL);
    }
    return images == s.icons.shellImages ? info.iIcon : -1;
}
void refresh_file_images(State& s) {
    s.icons.fileImages.clear();
    s.icons.genericImage = shell_image(s, L"file", FILE_ATTRIBUTE_NORMAL);
    s.icons.folderImage = shell_image(s, L"folder", FILE_ATTRIBUTE_DIRECTORY);
}
int row_image(State& s, size_t index) {
    if (index >= s.workspace.active().rows.size())
        return -1;
    const auto& row = s.workspace.active().rows[index];
    if (row.directory)
        return s.icons.folderImage;
    auto name = std::wstring_view(row.name);
    auto slash = name.find_last_of(L"\\/");
    if (slash != name.npos)
        name.remove_prefix(slash + 1);
    auto dot = name.find_last_of(L'.');
    if (dot == name.npos || dot == 0 || dot + 1 == name.size())
        return s.icons.genericImage;
    auto extension = name.substr(dot);
    // SHGetFileInfo's path argument is MAX_PATH-limited. Reject characters
    // that could turn the synthetic name into a path or alternate stream.
    if (extension.size() >= MAX_PATH - 5 || extension.find_first_of(L"\\/:*?\"<>|") != extension.npos ||
        std::ranges::any_of(extension, [](wchar_t c) { return c < 32; }))
        return s.icons.genericImage;
    std::wstring key(extension);
    CharLowerBuffW(key.data(), static_cast<DWORD>(key.size()));
    if (auto found = s.icons.fileImages.find(key); found != s.icons.fileImages.end())
        return found->second;
    auto synthetic = L"file" + key;
    auto image = shell_image(s, synthetic.c_str(), FILE_ATTRIBUTE_NORMAL);
    if (image < 0)
        image = s.icons.genericImage;
    s.icons.fileImages.emplace(std::move(key), image);
    return image;
}
void draw_file_image(State& s, HDC dc, RECT rect, int image, COLORREF background) {
    auto brush = CreateSolidBrush(background);
    if (brush) {
        FillRect(dc, &rect, brush);
        DeleteObject(brush);
    }
    if (!s.icons.shellImages || image < 0)
        return;
    int size = std::min(
        {s.render.px(18), static_cast<int>(rect.bottom - rect.top) - 2, static_cast<int>(rect.right - rect.left) - 2});
    if (size <= 0)
        return;
    auto icon = ImageList_GetIcon(s.icons.shellImages, image, ILD_TRANSPARENT);
    if (!icon)
        return;
    DrawIconEx(dc, rect.left + (rect.right - rect.left - size) / 2, rect.top + (rect.bottom - rect.top - size) / 2,
               icon, size, size, 0, nullptr, DI_NORMAL);
    DestroyIcon(icon);
}
LRESULT draw_list(State& s, NMLVCUSTOMDRAW& draw) {
    // The mirrored native ListView owns its bidi text, icons and column geometry.
    // Do not bind a Direct2D DC target to its mirrored device context.
    if (i18n::rtl())
        return CDRF_DODEFAULT;
    switch (draw.nmcd.dwDrawStage) {
    case CDDS_PREPAINT:
        return CDRF_NOTIFYITEMDRAW;
    case CDDS_ITEMPREPAINT:
        return CDRF_NOTIFYSUBITEMDRAW;
    case CDDS_ITEMPREPAINT | CDDS_SUBITEM: {
        auto index = static_cast<int>(draw.nmcd.dwItemSpec);
        if (index < 0)
            return CDRF_DODEFAULT;
        RECT rect{};
        if (!ListView_GetSubItemRect(s.window.list, index, draw.iSubItem, LVIR_BOUNDS, &rect))
            return CDRF_DODEFAULT;
        if (draw.iSubItem == 0) {
            RECT column{};
            auto header = ListView_GetHeader(s.window.list);
            if (header && Header_GetItemRect(header, 0, &column)) {
                MapWindowPoints(header, s.window.list, reinterpret_cast<POINT*>(&column), 2);
                rect.left = column.left;
                rect.right = column.right;
            }
        }
        const auto selected = (ListView_GetItemState(s.window.list, index, LVIS_SELECTED) & LVIS_SELECTED) != 0;
        auto fg = selected ? GetSysColor(COLOR_HIGHLIGHTTEXT) : s.render.fg(),
             bg = selected ? GetSysColor(COLOR_HIGHLIGHT) : s.render.panel();
        auto rowIndex = s.workspace.active().pageStart + static_cast<size_t>(index);
        auto text = cell_text(s, rowIndex, draw.iSubItem);
        auto textRect = rect;
        int image = draw.iSubItem == 0 ? row_image(s, rowIndex) : -1;
        if (image >= 0 && s.icons.shellImages)
            textRect.left = std::min(textRect.right, textRect.left + s.render.px(26));
        if (draw_cell(s.render, s.settings.values().appearance, draw.nmcd.hdc, textRect, text, s.render.listText.Get(),
                      fg, bg, draw.iSubItem == 1 || draw.iSubItem == 3)) {
            if (image >= 0 && s.icons.shellImages) {
                auto iconRect = rect;
                iconRect.right = textRect.left;
                draw_file_image(s, draw.nmcd.hdc, iconRect, image, bg);
            }
            if (draw.iSubItem == 0 && (draw.nmcd.uItemState & CDIS_FOCUS) && GetFocus() == s.window.list)
                DrawFocusRect(draw.nmcd.hdc, &rect);
            return CDRF_SKIPDEFAULT;
        }
        draw.clrText = fg;
        draw.clrTextBk = bg;
        return CDRF_DODEFAULT;
    }
    default:
        return CDRF_DODEFAULT;
    }
}
}
