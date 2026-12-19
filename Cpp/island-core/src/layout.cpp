#include "store.h"
#include <set>

namespace island {
Object defaultLayout() {
    return Object::Parse(LR"({"version":1,"enabled":false,"alignment":0,"gap":8,"coverSize":56,"showCover":true,
        "modules":[{"kind":"header","visible":true},{"kind":"lyrics","visible":true},{"kind":"translation","visible":true},
        {"kind":"status","visible":true},{"kind":"progress","visible":true},{"kind":"controls","visible":true}],
        "controls":[9,16,3,4,5,6,7],"transportTheme":"Layered","barStyle":"Normal","thumbStyle":"Pill","thumbEnabled":false,"thumbSpin":false})");
}

static constexpr std::pair<unsigned, View> labels[]{
    {0, L"专辑封面"},     {1, L"歌曲标题"},  {2, L"歌手"},       {3, L"当前歌词"},
    {4, L"翻译与下一句"}, {5, L"播放状态"},  {6, L"播放进度条"}, {7, L"当前时间"},
    {8, L"歌曲时长"},     {41, L"喜欢"},     {35, L"上一首"},    {36, L"播放 / 暂停"},
    {37, L"下一首"},      {38, L"翻译按钮"}, {39, L"设置按钮"},  {48, L"音量"}};

Array layoutElements(const PanelGeometry& panel) {
    Array result;
    for (auto [id, name] : labels) {
        auto box = panel.boxes[id];
        if (box.width <= 0 || box.height <= 0) continue;
        Object item;
        item.SetNamedValue(L"id", num(id));
        item.SetNamedValue(L"label", str(name));
        item.SetNamedValue(L"resizable", flag(id >= 1 && id <= 6));
        item.SetNamedValue(L"x", num(box.left));
        item.SetNamedValue(L"y", num(box.top));
        item.SetNamedValue(L"w", num(box.width));
        item.SetNamedValue(L"h", num(box.height));
        result.Append(item);
    }
    return result;
}

PanelGeometry layoutGeometry(const Object& layout, float font) {
    require(layout.GetNamedNumber(L"version") == 1, L"布局版本无效");
    auto bounded = [](const Object& source, View key, double low, double high) {
        auto number = source.GetNamedNumber(key);
        require(number >= low && number <= high, L"布局参数超出范围");
        return static_cast<float>(number);
    };
    PanelGeometry panel;
    const bool enabled = layout.GetNamedBoolean(L"enabled");
    auto& boxes = panel.boxes;
    panel.alignment = integer(layout, L"alignment", 0, 0, 2);
    auto gap = bounded(layout, L"gap", 4, 16);
    auto cover = bounded(layout, L"coverSize", 40, 80);
    if (!layout.GetNamedBoolean(L"showCover")) cover = 0;
    auto controls = layout.GetNamedArray(L"controls");
    std::vector<unsigned> order;
    std::set<unsigned> ids;
    for (auto button : controls) {
        auto number = button.GetNumber();
        if (number == 2) continue;
        require(number >= 3 && number <= 16 && std::floor(number) == number, L"按钮无效");
        auto id = static_cast<unsigned>(number) + 32;
        require(std::ranges::any_of(panelButtons, [&](auto pair) { return pair.first == id; }) && ids.insert(id).second,
                L"播放按钮排列无效");
        order.push_back(id);
    }
    require(ids.contains(36), L"必须保留播放按钮");
    auto modules = layout.GetNamedArray(L"modules");
    require(modules.Size() == 6, L"布局需要六个模块");
    constexpr View names[]{L"header", L"lyrics", L"translation", L"status", L"progress", L"controls"};
    std::set<Text> seen;
    float upper = 18;
    bool preset =
        !panel.alignment && gap == 8 && cover == 56 && order == std::vector<unsigned>{41, 48, 35, 36, 37, 38, 39};
    for (unsigned index = 0; index < modules.Size(); ++index) {
        auto module = modules.GetObjectAt(index);
        auto name = field(module, L"kind");
        require(std::ranges::find(names, name) != std::end(names) && seen.insert(name).second, L"模块缺失或重复");
        bool visible = module.GetNamedBoolean(L"visible");
        preset &= visible && name == names[index];
        if (!visible) {
            require(name != L"header" && name != L"controls", L"歌曲信息与播放控制需要保留");
            continue;
        }
        if (name == L"header") {
            float left = cover > 0 ? cover + 36 : 20;
            float depth = std::max(48.f, cover);
            if (cover) boxes[0] = {20, upper, cover, cover};
            boxes[1] = {left, upper + (depth - 46) / 2, 384 - left, 24};
            boxes[2] = {left, boxes[1].top + 28, 384 - left, 18};
            upper += depth;
        } else if (name == L"lyrics") {
            boxes[3] = {20, upper, 364, font + 12};
            upper += font + 12;
        } else if (name == L"translation") {
            boxes[4] = {20, upper, 364, 18};
            upper += 18;
        } else if (name == L"status") {
            boxes[5] = {20, upper, 364, 16};
            upper += 16;
        } else if (name == L"progress") {
            boxes[6] = {16, upper, 372, 22};
            boxes[7] = {20, upper + 20, 70, 14};
            boxes[8] = {314, upper + 20, 70, 14};
            upper += 46;
        } else {
            float left = 20 + (364 - 40 * static_cast<float>(order.size())) * panel.alignment / 2;
            for (unsigned id : order) {
                float side = id == 36 ? 40.f : 28.f;
                boxes[id] = {left, upper + (44 - side) / 2, side, side};
                left += side + 12;
            }
            upper += 44;
        }
        upper += gap;
    }
    float fit = std::min(1.f, 132 / (upper - gap - 18));
    for (auto& box : boxes)
        if (box.height > 0) {
            box.top = 18 + (box.top - 18) * fit;
            box.height *= fit;
        }
    boxes[0].width = boxes[0].height;
    if (preset || !enabled) {
        panel = {};
        boxes[0] = {18, 16, 50, 50};
        boxes[3] = {81, 18, 262, 25};
        boxes[4] = {81, 45, 262, 20};
        boxes[5] = {356, 18, 30, 30};
        boxes[6] = {59, 70, 286, 28};
        boxes[7] = {18, 77, 40, 16};
        boxes[8] = {350, 77, 40, 16};
        MusicLayout row(404, 1);
        for (auto& button : row.buttons)
            for (auto [id, control] : panelButtons)
                if (button.control == control)
                    boxes[id] = {button.center - button.size / 2, row.row - button.size / 2, button.size, button.size};
    }
    auto placements = layout.HasKey(L"elements") ? layout.GetNamedArray(L"elements") : Array{};
    panel.preset = preset || !enabled;
    require(placements.Size() <= 17, L"画布元素过多");
    ids.clear();
    for (auto item : placements) {
        auto placement = item.GetObject();
        auto id = integer(placement, L"element", UINT_MAX, 0, 48);
        if (id == 34) continue;
        require(std::ranges::any_of(labels, [&](auto pair) { return pair.first == id; }) && ids.insert(id).second,
                L"画布元素无效");
        auto left = bounded(placement, L"x", 12, 388) * 1.01f;
        auto top = bounded(placement, L"y", 12, 600);
        auto& box = boxes[id];
        float width = box.width;
        if (placement.HasKey(L"width")) {
            require(id >= 1 && id <= 6, L"该元素不可缩放");
            width = bounded(placement, L"width", 24, 376) * 1.01f;
        }
        if (!box.height || !enabled) continue;
        panel.preset = false;
        box.width = std::clamp(width, 1.f, 380.f);
        box.left = std::clamp(left, 12.f, 392 - box.width);
        box.top = std::clamp(top, 12.f, 158 - box.height);
    }
    return panel;
}
} // namespace island
