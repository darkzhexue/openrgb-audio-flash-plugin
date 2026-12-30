#include "LightingEditor.h"

#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHeaderView>
#include <QHash>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QSet>
#include <QSignalBlocker>
#include <QSlider>
#include <QSpinBox>
#include <QSplitter>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>

namespace
{
const QColor canvas("#151B25");
const QColor surface("#202938");
const QColor edge("#354159");
const QColor text("#EAF0FF");
const QColor secondary("#A7B5CB");
const QColor accent("#79D8FF");

QString GroupName(Lighting::Group group)
{
    switch(group)
    {
        case Lighting::Group::Case: return "机箱";
        case Lighting::Group::Keyboard: return "键盘";
        default: return "其他设备";
    }
}

const std::array<QString, 12> effectNames{
    "关键帧", "彩虹波浪", "双色呼吸", "色谱循环", "星光", "火焰",
    "旋转色轮", "固定颜色", "音频电平", "按键响应", "按键涟漪", "屏幕取色"
};

QString EffectName(Lighting::Effect effect)
{
    return effectNames[size_t(effect)];
}

QColor Color(RGBColor value)
{
    return QColor(RGBGetRValue(value), RGBGetGValue(value), RGBGetBValue(value));
}

QString Time(int milliseconds)
{
    return QString::number(milliseconds / 1000.0, 'f', 2) + " s";
}

QString KeyCaption(const QString& label)
{
    static const QHash<QString, QString> captions{
        {"Escape", "Esc"}, {"Caps Lock", "Caps"}, {"Num Lock", "Num"}, {"Scroll Lock", "Scr"},
        {"Left Control", "Ctrl"}, {"Right Control", "Ctrl"}, {"Left Shift", "Shift"},
        {"Right Shift", "Shift"}, {"Left Windows", "Win"}, {"Right Windows", "Win"},
        {"Left Alt", "Alt"}, {"Right Alt", "Alt"}, {"Backspace", "⌫"}, {"Return", "↵"},
        {"Insert", "Ins"}, {"Delete", "Del"}, {"Page Up", "Pg↑"}, {"Page Down", "Pg↓"},
        {"Up Arrow", "↑"}, {"Down Arrow", "↓"}, {"Left Arrow", "←"}, {"Right Arrow", "→"}
    };
    QString key = label.startsWith("Key: ") ? label.mid(5) : label;
    if(key.startsWith("Keypad ")) key = key.mid(7);
    return captions.value(key, key);
}

bool SameRegion(const Lighting::Target& left, const Lighting::Target& right)
{
    return left.scope == right.scope && left.group == right.group && left.device == right.device
        && left.zone == right.zone && left.segment == right.segment;
}

QLabel* Title(const QString& value, QWidget* parent)
{
    auto* label = new QLabel(value, parent);
    label->setProperty("heading", true);
    return label;
}
}

class SceneTimeline : public QWidget
{
public:
    explicit SceneTimeline(QWidget* parent) : QWidget(parent)
    {
        setMinimumHeight(121);
        setMouseTracking(true);
        setAccessibleName("可拖动的关键帧时间轴");
    }

    const Lighting::Scene* scene = nullptr;
    int track = -1;
    int frame = -1;
    int time = 0;
    std::function<void(int, int)> select;
    std::function<void(int)> seek;
    std::function<void(int, int)> add;
    std::function<void(int, int, int)> move;

    void Refresh()
    {
        setMinimumHeight(std::max(121, Ruler + int(scene->tracks.size()) * Row + 8));
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.fillRect(rect(), canvas);
        if(!scene) return;

        painter.fillRect(0, 0, width(), Ruler, surface);
        painter.setPen(secondary);
        painter.drawText(QRect(12, 0, Label - 12, Ruler), Qt::AlignVCenter, "区域轨道");
        const int steps = std::clamp((width() - Label) / 87, 2, 10);
        for(int i = 0; i <= steps; ++i)
        {
            int tick = scene->duration * i / steps;
            int x = X(tick);
            painter.setPen(edge);
            painter.drawLine(x, Ruler - 5, x, height());
            painter.setPen(secondary);
            QRect caption(x - 32, 0, 64, Ruler - 4);
            caption.moveLeft(std::clamp(caption.left(), Label + 2, std::max(Label + 2, width() - 67)));
            painter.drawText(caption, Qt::AlignCenter, Time(tick));
        }

        for(int i = 0; i < int(scene->tracks.size()); ++i)
        {
            const auto& layer = scene->tracks[i];
            int y = Ruler + i * Row;
            painter.fillRect(0, y, Label, Row - 1, track == i ? QColor("#293D54") : surface);
            painter.setPen(layer.muted ? secondary : text);
            auto name = QString::fromStdString(layer.name);
            if(layer.muted) name += " · 静音";
            if(layer.audio) name += " · 音乐";
            painter.drawText(QRect(12, y, Label - 18, Row), Qt::AlignVCenter,
                             painter.fontMetrics().elidedText(name, Qt::ElideRight, Label - 20));
            painter.setPen(edge);
            painter.drawLine(Label, y + Row - 1, width(), y + Row - 1);
            const auto center = y + Row / 2;
            if(layer.pattern.effect != Lighting::Effect::Keyframes)
            {
                QRect band(X(0), center - 9, X(scene->duration) - X(0), 18);
                QColor base = Color(layer.pattern.color);
                painter.setPen(Qt::NoPen);
                painter.setBrush(layer.muted ? edge : base.darker(300));
                painter.drawRoundedRect(band, 4, 4);
                painter.setPen(text);
                painter.drawText(band.adjusted(8, 0, 0, 0), Qt::AlignVCenter, EffectName(layer.pattern.effect));
                continue;
            }
            if(layer.frames.size() > 1)
            {
                painter.setPen(QPen(layer.muted ? edge : QColor("#506681"), 2));
                painter.drawLine(X(layer.frames.front().time), center, X(layer.frames.back().time), center);
            }
            for(const auto& key : layer.frames)
            {
                bool highlighted = i == track && key.time == frame;
                int x = X(i == dragTrack && key.time == dragFrom ? dragTo : key.time);
                const int radius = highlighted ? 8 : 6;
                painter.setBrush(layer.muted ? surface : Color(key.color).lighter(key.level == 0 ? 70 : 125));
                painter.setPen(QPen(highlighted ? QColor("#FFFFFF") : secondary, highlighted ? 2 : 1));
                painter.drawPolygon(QPolygon({QPoint(x, center - radius), QPoint(x + radius, center),
                                              QPoint(x, center + radius), QPoint(x - radius, center)}));
            }
        }
        if(scene->tracks.empty())
        {
            painter.setPen(secondary);
            painter.drawText(QRect(14, Ruler, width() - 28, 66), Qt::AlignCenter, "从设备与区域面板添加轨道");
        }
        int cursor = X(time);
        painter.setPen(QPen(accent, 2));
        painter.drawLine(cursor, Ruler - 4, cursor, height());
        painter.setBrush(accent);
        painter.drawPolygon(QPolygon({QPoint(cursor - 5, Ruler - 6), QPoint(cursor + 5, Ruler - 6), QPoint(cursor, Ruler)}));
    }

    void mousePressEvent(QMouseEvent* event) override
    {
        if(!scene || event->button() != Qt::LeftButton) return;
        const QPoint point = event->position().toPoint();
        const int row = RowAt(point);
        if(row < 0)
        {
            scrubbing = true;
            seek(At(point.x()));
            return;
        }
        int onFrame = -1;
        int closest = 10;
        if(point.x() >= Label)
        {
            for(const auto& key : scene->tracks[row].frames)
            {
                int distance = std::abs(X(key.time) - point.x());
                if(distance < closest)
                {
                    closest = distance;
                    onFrame = key.time;
                }
            }
        }
        if(onFrame >= 0)
        {
            dragTrack = row;
            dragFrom = dragTo = onFrame;
            dragX = point.x();
        }
        else if(point.x() >= Label)
        {
            scrubbing = true;
            seek(At(point.x()));
        }
        select(row, onFrame);
    }

    void mouseMoveEvent(QMouseEvent* event) override
    {
        if(!(event->buttons() & Qt::LeftButton)) return;
        int x = int(event->position().x());
        if(dragTrack >= 0 && (dragTo != dragFrom || std::abs(x - dragX) > 3))
        {
            dragTo = At(X(dragFrom) + x - dragX);
            seek(dragTo);
        }
        else if(scrubbing)
        {
            seek(At(x));
        }
    }

    void mouseReleaseEvent(QMouseEvent* event) override
    {
        if(event->button() != Qt::LeftButton) return;
        int row = dragTrack;
        dragTrack = -1;
        scrubbing = false;
        if(row >= 0 && dragFrom != dragTo)
        {
            move(row, dragFrom, dragTo);
        }
        update();
    }

    void mouseDoubleClickEvent(QMouseEvent* event) override
    {
        QPoint point = event->position().toPoint();
        int row = RowAt(point);
        if(event->button() == Qt::LeftButton && row >= 0 && point.x() >= Label)
        {
            dragTrack = -1;
            scrubbing = false;
            add(row, At(point.x()));
        }
    }

private:
    static constexpr int Label = 132;
    static constexpr int Ruler = 29;
    static constexpr int Row = 34;
    int dragTrack = -1;
    int dragFrom = 0;
    int dragTo = 0;
    int dragX = 0;
    bool scrubbing = false;

    int X(int milliseconds) const { return Label + 8 + milliseconds * std::max(1, width() - Label - 24) / scene->duration; }
    int At(int x) const
    {
        return std::clamp(int(std::lround(double(x - Label - 8) * scene->duration / std::max(1, width() - Label - 24))),
                          0, scene->duration);
    }
    int RowAt(QPoint point) const
    {
        if(!scene || point.y() < Ruler) return -1;
        const int row = (point.y() - Ruler) / Row;
        return row < int(scene->tracks.size()) ? row : -1;
    }
};

class RegionPreview : public QWidget
{
public:
    struct Cell
    {
        int led;
        int column;
        int row;
        QString label;
        bool inside;
    };

    explicit RegionPreview(QWidget* parent) : QWidget(parent)
    {
        setMinimumSize(230, 156);
        setMouseTracking(true);
        setAccessibleName("设备区域与选中灯珠的屏幕预览");
    }

    std::vector<Cell> cells;
    int columns = 0;
    int rows = 0;
    int zoneStart = 0;
    bool selectable = false;
    bool overview = true;
    QSet<unsigned int> selected;
    Lighting::Pixels pixels;
    std::array<std::vector<RGBColor>, 3> groupColors;
    std::array<int, 3> count{};
    std::function<void()> selectionChanged;

protected:
    QRectF Area(const Cell& cell) const
    {
        double unit = std::min((width() - 24.0) / std::max(1, columns), (height() - 22.0) / std::max(1, rows));
        unit = std::clamp(unit, 1.0, 44.0);
        const double left = (width() - unit * columns) / 2;
        const double top = (height() - unit * rows) / 2;
        double inset = unit >= 10 ? 2 : 0;
        return QRectF(left + cell.column * unit + inset, top + cell.row * unit + inset, unit - 2 * inset, unit - 2 * inset);
    }

    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.fillRect(rect(), canvas);
        if(overview)
        {
            for(int i = 0; i < 3; ++i)
            {
                const int y = 10 + i * (height() - 20) / 3;
                const QRect card(10, y, width() - 20, (height() - 20) / 3 - 5);
                p.setPen(edge);
                p.setBrush(surface);
                p.drawRoundedRect(card, 6, 6);
                p.setPen(text);
                p.drawText(card.adjusted(10, 0, -90, 0), Qt::AlignVCenter, GroupName(Lighting::Group(i)));
                p.setPen(secondary);
                p.drawText(card.adjusted(0, 0, -10, 0), Qt::AlignRight | Qt::AlignVCenter,
                           count[i] == 0 ? "未连接" : QString("%1 个设备").arg(count[i]));
                int dots = std::clamp((width() - 178) / 16, 3, 16);
                for(int j = 0; j < dots; ++j)
                {
                    auto& colors = groupColors[i];
                    auto rgb = colors.empty() ? 0 : colors[size_t(j) * colors.size() / dots];
                    p.setPen(edge);
                    p.setBrush(rgb ? Color(rgb) : canvas);
                    p.drawEllipse(QPoint(card.left() + 76 + j * 15, card.center().y()), 5, 5);
                }
            }
            return;
        }
        if(cells.empty())
        {
            p.setPen(secondary);
            p.drawText(rect().adjusted(10, 0, -10, 0), Qt::AlignCenter | Qt::TextWordWrap, "这个区域没有可预览的灯珠");
            return;
        }
        for(const Cell& cell : cells)
        {
            const QRectF bounds = Area(cell);
            const auto rgb = size_t(cell.led) < pixels.size() ? pixels[cell.led] : std::nullopt;
            const bool marked = selected.contains(unsigned(cell.led - zoneStart));
            p.setBrush(rgb ? Color(*rgb) : surface);
            p.setPen(QPen(marked ? accent : edge, marked ? 2 : 1));
            p.setOpacity(cell.inside || marked ? 1.0 : 0.35);
            p.drawRoundedRect(bounds, 3, 3);
            if(bounds.width() >= 13)
            {
                auto font = p.font();
                font.setPixelSize(std::clamp(int(bounds.width() / 2.25), 8, 13));
                p.setFont(font);
                p.setPen(rgb && Color(*rgb).lightness() > 135 ? canvas : text);
                p.drawText(bounds.adjusted(1, 0, -1, 0), Qt::AlignCenter,
                           p.fontMetrics().elidedText(KeyCaption(cell.label), Qt::ElideRight, int(bounds.width() - 2)));
            }
        }
    }

    void mousePressEvent(QMouseEvent* event) override
    {
        if(!selectable || event->button() != Qt::LeftButton) return;
        for(const auto& cell : cells)
        {
            if(!cell.inside || !Area(cell).contains(event->position())) continue;
            addMode = !selected.contains(unsigned(cell.led - zoneStart));
            PaintSelectionAt(event->position());
            return;
        }
    }

    void mouseMoveEvent(QMouseEvent* event) override
    {
        if(!selectable) return;
        setToolTip(QString());
        for(const auto& cell : cells)
        {
            if(Area(cell).contains(event->position()))
            {
                setToolTip(cell.label);
                break;
            }
        }
        if(event->buttons() & Qt::LeftButton) PaintSelectionAt(event->position());
    }

private:
    bool addMode = true;
    void PaintSelectionAt(const QPointF& point)
    {
        for(const auto& cell : cells)
        {
            if(!cell.inside || !Area(cell).contains(point)) continue;
            auto index = unsigned(cell.led - zoneStart);
            if(addMode) selected.insert(index);
            else selected.remove(index);
            selectionChanged();
            update();
            break;
        }
    }
};

LightingEditor::LightingEditor(std::vector<Lighting::Scene> initial, int index, int speed, QWidget* parent)
    : QWidget(parent), scenes(std::move(initial)), playbackSpeed(speed)
{
    if(scenes.empty()) scenes.push_back(Lighting::StarterScene());
    selected = std::clamp(index, 0, int(scenes.size()) - 1);
    BuildUi();
    RebuildRegions();
    SelectScene(selected);
}

void LightingEditor::BuildUi()
{
    setObjectName("LightingEditor");
    setStyleSheet(R"(
        #LightingEditor { background: #151B25; }
        #LightingEditor QLabel, #LightingEditor QCheckBox { color: #DCE7F9; }
        #LightingEditor QLabel[heading="true"] { color: #F4F8FF; font-weight: bold; }
        #LightingEditor QWidget[panel="true"] { background: #202938; border-radius: 5px; }
        #LightingEditor QComboBox, #LightingEditor QSpinBox, #LightingEditor QLineEdit,
        #LightingEditor QPushButton, #LightingEditor QTreeWidget {
            background: #293548; color: #ECF4FF; border: 1px solid #414F68; border-radius: 4px;
            padding: 4px 6px; min-height: 19px;
        }
        #LightingEditor QComboBox QAbstractItemView { background: #293548; color: #ECF4FF; selection-background-color: #375978; }
        #LightingEditor QTreeWidget::item { padding: 3px 1px; }
        #LightingEditor QTreeWidget::item:selected { background: #375978; color: #FFFFFF; }
        #LightingEditor QPushButton:hover { background: #394D66; }
        #LightingEditor QPushButton:disabled, #LightingEditor QSpinBox:disabled,
        #LightingEditor QComboBox:disabled { color: #8895A9; background: #252E3C; }
        #LightingEditor QPushButton[primary="true"] { background: #79D8FF; color: #102134; font-weight: bold; }
        #LightingEditor QPushButton[primary="true"]:hover { background: #AAE8FF; }
        #LightingEditor QScrollArea { background: #151B25; border: 1px solid #354159; }
    )");
    auto* body = new QVBoxLayout(this);
    body->setContentsMargins(10, 10, 10, 10);
    body->setSpacing(8);
    auto* toolbar = new QHBoxLayout();
    toolbar->addWidget(Title("灯效", this));
    scenePicker = new QComboBox(this);
    scenePicker->setAccessibleName("灯效方案");
    scenePicker->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    scenePicker->setMinimumContentsLength(12);
    toolbar->addWidget(scenePicker, 1);
    auto button = [this](QLayout* layout, const QString& title)
    {
        auto* item = new QPushButton(title, this);
        layout->addWidget(item);
        return item;
    };
    auto* create = button(toolbar, "新建");
    auto* presets = button(toolbar, "灯效预设");
    auto* presetMenu = new QMenu(presets);
    for(size_t i = 1; i < effectNames.size(); ++i)
    {
        auto effect = Lighting::Effect(i);
        auto* action = presetMenu->addAction(effectNames[i]);
        connect(action, &QAction::triggered, this, [this, effect]() { AddPreset(effect); });
    }
    presets->setMenu(presetMenu);
    auto* duplicate = button(toolbar, "复制");
    auto* rename = button(toolbar, "改名");
    auto* deleteScene = button(toolbar, "删除方案");
    undo = button(toolbar, "撤销");
    redo = button(toolbar, "重做");
    body->addLayout(toolbar);

    auto* playback = new QHBoxLayout();
    play = button(playback, "预览播放");
    auto* rewind = button(playback, "回到开头");
    timeLabel = new QLabel("0.00 s", this);
    timeLabel->setMinimumWidth(65);
    playback->addWidget(timeLabel);
    duration = new QSpinBox(this);
    duration->setRange(Lighting::MinDuration, Lighting::MaxDuration);
    duration->setSingleStep(250);
    duration->setSuffix(" ms");
    duration->setKeyboardTracking(false);
    duration->setAccessibleName("方案时长（毫秒）");
    duration->setToolTip("删除或前移末尾关键帧后，才可将总时长缩到更早");
    playback->addWidget(new QLabel("时长", this));
    playback->addWidget(duration);
    loop = new QCheckBox("循环", this);
    playback->addWidget(loop);
    auto* speedLabel = new QLabel("速度", this);
    auto* speedSlider = new QSlider(Qt::Horizontal, this);
    speedSlider->setRange(Lighting::MinPlaybackSpeed, Lighting::MaxPlaybackSpeed);
    speedSlider->setSingleStep(5);
    speedSlider->setPageStep(25);
    speedSlider->setValue(playbackSpeed);
    speedSlider->setMinimumWidth(74);
    speedSlider->setMaximumWidth(128);
    speedSlider->setAccessibleName("动画播放速度滑块");
    auto* speedValue = new QSpinBox(this);
    speedValue->setRange(Lighting::MinPlaybackSpeed, Lighting::MaxPlaybackSpeed);
    speedValue->setSingleStep(25);
    speedValue->setSuffix("%");
    speedValue->setValue(playbackSpeed);
    speedValue->setKeyboardTracking(false);
    speedValue->setAccessibleName("动画播放速度百分比");
    speedLabel->setBuddy(speedValue);
    const QString speedHelp = "调整屏幕预览和设备输出的动画速度。100% 为原速。";
    speedSlider->setToolTip(speedHelp);
    speedValue->setToolTip(speedHelp);
    playback->addSpacing(8);
    playback->addWidget(speedLabel);
    playback->addWidget(speedSlider, 1);
    playback->addWidget(speedValue);
    connect(speedSlider, &QSlider::valueChanged, speedValue, &QSpinBox::setValue);
    connect(speedValue, &QSpinBox::valueChanged, this, [this, speedSlider](int percent)
    {
        const QSignalBlocker block(speedSlider);
        speedSlider->setValue(percent);
        if(playing) previewPosition.SetSpeed(percent, previewClock.elapsed());
        playbackSpeed = percent;
        emit PlaybackSpeedChanged(percent);
    });
    playback->addStretch(1);
    output = button(playback, "输出到设备");
    output->setProperty("primary", true);
    stop = button(playback, "停止输出");
    body->addLayout(playback);

    auto* panels = new QSplitter(Qt::Horizontal, this);
    panels->setChildrenCollapsible(false);
    auto panel = [panels](int minimumWidth)
    {
        auto* widget = new QWidget(panels);
        widget->setProperty("panel", true);
        widget->setMinimumWidth(minimumWidth);
        auto* layout = new QVBoxLayout(widget);
        layout->setContentsMargins(8, 8, 8, 8);
        layout->setSpacing(5);
        panels->addWidget(widget);
        return layout;
    };
    auto* regionsLayout = panel(174);
    regionsLayout->addWidget(Title("设备与区域", this));
    regionTree = new QTreeWidget(this);
    regionTree->setHeaderHidden(true);
    regionTree->setUniformRowHeights(true);
    regionTree->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    regionTree->header()->setSectionResizeMode(QHeaderView::Stretch);
    regionTree->setIndentation(14);
    regionTree->setAccessibleName("设备与区域树");
    regionTree->setMinimumHeight(126);
    regionsLayout->addWidget(regionTree, 1);
    addRegion = button(regionsLayout, "添加区域轨道");
    addPixels = button(regionsLayout, "添加所选灯珠");
    retarget = button(regionsLayout, "更换轨道区域");
    retarget->setToolTip("将当前轨道指向所选区域或灯珠，保留已有关键帧");

    auto* previewLayout = panel(246);
    previewLayout->addWidget(Title("屏幕预览", this));
    preview = new RegionPreview(this);
    previewLayout->addWidget(preview, 1);
    regionInfo = new QLabel(this);
    regionInfo->setWordWrap(true);
    regionInfo->setMinimumHeight(36);
    previewLayout->addWidget(regionInfo);

    auto* inspect = panel(197);
    inspect->addWidget(Title("轨道与关键帧", this));
    trackName = new QLineEdit(this);
    trackName->setAccessibleName("轨道名称");
    trackName->setPlaceholderText("选中轨道后可改名");
    trackName->setMaxLength(60);
    inspect->addWidget(trackName);
    trackTarget = new QLabel(this);
    trackTarget->setWordWrap(true);
    inspect->addWidget(trackTarget);
    auto* switches = new QHBoxLayout();
    mute = new QCheckBox("静音", this);
    audioTrack = new QCheckBox("随音乐", this);
    switches->addWidget(mute);
    switches->addWidget(audioTrack);
    inspect->addLayout(switches);
    patternButton = button(inspect, "轨道效果");
    connect(patternButton, &QPushButton::clicked, this, &LightingEditor::EditPattern);
    auto* fields = new QFormLayout();
    fields->setContentsMargins(0, 2, 0, 0);
    frameTime = new QSpinBox(this);
    frameTime->setSuffix(" ms");
    frameTime->setKeyboardTracking(false);
    frameTime->setAccessibleName("关键帧时间");
    fields->addRow("时间", frameTime);
    frameColor = new QPushButton("选色…", this);
    frameColor->setAccessibleName("关键帧颜色");
    fields->addRow("颜色", frameColor);
    frameLevel = new QSpinBox(this);
    frameLevel->setRange(0, 100);
    frameLevel->setSuffix(" %");
    frameLevel->setKeyboardTracking(false);
    frameLevel->setAccessibleName("关键帧亮度");
    fields->addRow("亮度", frameLevel);
    curve = new QComboBox(this);
    curve->addItems({"线性", "平滑", "阶跃"});
    curve->setAccessibleName("到下一帧的过渡");
    fields->addRow("过渡", curve);
    inspect->addLayout(fields);
    inspect->addStretch(1);
    panels->setStretchFactor(0, 1);
    panels->setStretchFactor(1, 4);
    panels->setStretchFactor(2, 1);
    panels->setSizes({190, 470, 210});
    body->addWidget(panels, 3);

    auto* tools = new QHBoxLayout();
    tools->addWidget(Title("时间轴", this));
    addKey = button(tools, "添加关键帧");
    removeKey = button(tools, "删除帧");
    trackUp = button(tools, "上移");
    trackDown = button(tools, "下移");
    removeTrack = button(tools, "删除轨道");
    tools->addStretch(1);
    outputStatus = new QLabel(this);
    tools->addWidget(outputStatus);
    body->addLayout(tools);

    auto* scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setMinimumHeight(108);
    timeline = new SceneTimeline(scroll);
    scroll->setWidget(timeline);
    body->addWidget(scroll, 2);

    auto* timelineHint = new QLabel("点击刻度定位 · 双击轨道加帧 · 拖动菱形移帧 · 重叠时下方轨道优先", this);
    timelineHint->setWordWrap(true);
    body->addWidget(timelineHint);

    timer = new QTimer(this);
    timer->setInterval(25);
    connect(timer, &QTimer::timeout, this, [this]()
    {
        elapsedTime = previewPosition.Position(previewClock.elapsed());
        time = Lighting::Playhead(Scene(), elapsedTime);
        if(!Scene().loop && elapsedTime >= Scene().duration) StopPreview();
        RefreshPreview();
    });
    timeline->select = [this](int row, int ms) { SelectTrack(row, ms); };
    timeline->seek = [this](int ms) { SetTime(ms); };
    timeline->add = [this](int row, int ms) { AddFrame(row, ms); };
    timeline->move = [this](int row, int from, int to) { MoveFrame(row, from, to); };
    preview->selectionChanged = [this]()
    {
        addPixels->setEnabled(!preview->selected.isEmpty() && Scene().tracks.size() < Lighting::MaxTracks);
        retarget->setText(preview->selected.isEmpty() ? "更换轨道区域" : "更换为所选灯珠");
        regionInfo->setText(QString("可拖选灯珠或按键 · 已选 %1").arg(preview->selected.size()));
    };

    connect(scenePicker, &QComboBox::currentIndexChanged, this, &LightingEditor::SelectScene);
    connect(create, &QPushButton::clicked, this, [this]()
    {
        if(scenes.size() >= Lighting::MaxScenes) return;
        bool ok = false;
        auto name = QInputDialog::getText(this, "新建灯效方案", "方案名称", QLineEdit::Normal, "新灯效", &ok).trimmed();
        if(!ok || name.isEmpty()) return;
        Remember();
        Lighting::Scene scene;
        scene.name = name.left(60).toStdString();
        scenes.push_back(std::move(scene));
        SelectScene(int(scenes.size()) - 1);
    });
    connect(duplicate, &QPushButton::clicked, this, [this]()
    {
        if(scenes.size() >= Lighting::MaxScenes) return;
        Remember();
        auto copy = Scene();
        copy.name = (QString::fromStdString(copy.name).left(54) + " 副本").toStdString();
        scenes.push_back(std::move(copy));
        SelectScene(int(scenes.size()) - 1);
    });
    connect(rename, &QPushButton::clicked, this, [this]()
    {
        int index = selected;
        bool ok = false;
        auto name = QInputDialog::getText(this, "修改方案名", "方案名称", QLineEdit::Normal,
                                           QString::fromStdString(Scene().name), &ok).trimmed().left(60);
        if(ok && selected == index && !name.isEmpty() && name.toStdString() != Scene().name)
        {
            Remember();
            Scene().name = name.toStdString();
            FinishEdit();
        }
    });
    connect(deleteScene, &QPushButton::clicked, this, [this]()
    {
        if(scenes.size() <= 1) return;
        Remember();
        scenes.erase(scenes.begin() + selected);
        SelectScene(std::min(selected, int(scenes.size()) - 1));
    });
    connect(undo, &QPushButton::clicked, this, [this]() { Restore(undoHistory, redoHistory); });
    connect(redo, &QPushButton::clicked, this, [this]() { Restore(redoHistory, undoHistory); });
    connect(play, &QPushButton::clicked, this, &LightingEditor::TogglePreview);
    connect(rewind, &QPushButton::clicked, this, [this]() { SetTime(0); });
    connect(output, &QPushButton::clicked, this, &LightingEditor::OutputRequested);
    connect(stop, &QPushButton::clicked, this, &LightingEditor::StopRequested);
    connect(duration, &QSpinBox::valueChanged, this, [this](int ms)
    {
        if(Scene().duration == ms) return;
        Remember();
        Scene().duration = ms;
        time = std::min(time, ms);
        FinishEdit();
    });
    connect(loop, &QCheckBox::toggled, this, [this](bool enabled)
    {
        Remember();
        Scene().loop = enabled;
        FinishEdit();
    });
    connect(regionTree, &QTreeWidget::currentItemChanged, this, [this]()
    {
        preview->selected.clear();
        RebuildPreview();
    });
    connect(regionTree, &QTreeWidget::itemDoubleClicked, this, [this]() { AddTrack(false); });
    connect(addRegion, &QPushButton::clicked, this, [this]() { AddTrack(false); });
    connect(addPixels, &QPushButton::clicked, this, [this]() { AddTrack(true); });
    connect(retarget, &QPushButton::clicked, this, &LightingEditor::RetargetTrack);
    connect(addKey, &QPushButton::clicked, this, [this]() { AddFrame(selectedTrack, time); });
    connect(removeKey, &QPushButton::clicked, this, [this]()
    {
        if(!Frame()) return;
        Remember();
        auto& keys = Track()->frames;
        keys.erase(std::remove_if(keys.begin(), keys.end(), [this](const auto& key) { return key.time == selectedFrame; }), keys.end());
        selectedFrame = -1;
        FinishEdit();
    });
    connect(trackUp, &QPushButton::clicked, this, [this]() { MoveTrack(-1); });
    connect(trackDown, &QPushButton::clicked, this, [this]() { MoveTrack(1); });
    connect(removeTrack, &QPushButton::clicked, this, [this]()
    {
        if(!Track()) return;
        Remember();
        Scene().tracks.erase(Scene().tracks.begin() + selectedTrack);
        selectedTrack = std::min(selectedTrack, int(Scene().tracks.size()) - 1);
        selectedFrame = -1;
        FinishEdit();
    });
    connect(trackName, &QLineEdit::editingFinished, this, [this]()
    {
        auto* track = Track();
        auto name = trackName->text().trimmed().toStdString();
        if(!track || name == track->name) return;
        if(name.empty())
        {
            RefreshInspector();
            return;
        }
        Remember();
        track->name = std::move(name);
        FinishEdit();
    });
    connect(mute, &QCheckBox::toggled, this, [this](bool enabled)
    {
        if(!Track()) return;
        Remember();
        Track()->muted = enabled;
        FinishEdit();
    });
    connect(audioTrack, &QCheckBox::toggled, this, [this](bool enabled)
    {
        if(!Track()) return;
        Remember();
        Track()->audio = enabled;
        FinishEdit();
    });
    connect(frameTime, &QSpinBox::valueChanged, this, [this](int ms)
    {
        if(Frame() && ms != selectedFrame) MoveFrame(selectedTrack, selectedFrame, ms);
    });
    connect(frameLevel, &QSpinBox::valueChanged, this, [this](int level)
    {
        if(!Frame()) return;
        auto key = *Frame();
        key.level = level;
        ApplyFrame(key);
    });
    connect(curve, &QComboBox::currentIndexChanged, this, [this](int index)
    {
        if(!Frame() || index < 0) return;
        auto key = *Frame();
        key.curve = Lighting::Curve(index);
        ApplyFrame(key);
    });
    connect(frameColor, &QPushButton::clicked, this, [this]()
    {
        if(!Frame()) return;
        auto color = QColorDialog::getColor(Color(Frame()->color), this, "关键帧颜色");
        if(!color.isValid() || !Frame()) return;
        auto key = *Frame();
        key.color = ToRGBColor(color.red(), color.green(), color.blue());
        ApplyFrame(key);
    });
}

Lighting::Track* LightingEditor::Track()
{
    return selectedTrack >= 0 && selectedTrack < int(Scene().tracks.size()) ? &Scene().tracks[selectedTrack] : nullptr;
}

Lighting::Frame* LightingEditor::Frame()
{
    if(!Track() || selectedFrame < 0) return nullptr;
    for(auto& frame : Track()->frames)
    {
        if(frame.time == selectedFrame) return &frame;
    }
    return nullptr;
}

void LightingEditor::RefreshScenes()
{
    const QSignalBlocker pickerBlock(scenePicker), durationBlock(duration), loopBlock(loop);
    scenePicker->clear();
    for(const auto& scene : scenes) scenePicker->addItem(QString::fromStdString(scene.name));
    scenePicker->setCurrentIndex(selected);
    int minDuration = Lighting::MinDuration;
    for(const auto& track : Scene().tracks)
    {
        if(!track.frames.empty()) minDuration = std::max(minDuration, track.frames.back().time);
    }
    duration->setMinimum(minDuration);
    duration->setValue(Scene().duration);
    loop->setChecked(Scene().loop);
    undo->setEnabled(!undoHistory.empty());
    redo->setEnabled(!redoHistory.empty());
}

void LightingEditor::SelectScene(int index)
{
    if(index < 0 || index >= int(scenes.size())) return;
    StopPreview();
    selected = index;
    selectedTrack = Scene().tracks.empty() ? -1 : 0;
    selectedFrame = Track() && !Track()->frames.empty() ? Track()->frames.front().time : -1;
    time = std::max(0, selectedFrame);
    elapsedTime = time;
    FinishEdit(true);
}

void LightingEditor::Remember()
{
    constexpr size_t maxUndo = 32;
    if(undoHistory.size() == maxUndo) undoHistory.erase(undoHistory.begin());
    undoHistory.push_back({scenes, selected});
    redoHistory.clear();
}

void LightingEditor::Restore(std::vector<Edit>& from, std::vector<Edit>& to)
{
    if(from.empty()) return;
    to.push_back({std::move(scenes), selected});
    auto edit = std::move(from.back());
    from.pop_back();
    scenes = std::move(edit.scenes);
    SelectScene(edit.selected);
}

void LightingEditor::FinishEdit(bool restart)
{
    timeline->scene = &Scene();
    timeline->Refresh();
    RefreshScenes();
    RefreshInspector();
    RebuildPreview();
    emit Changed(restart);
}

void LightingEditor::SelectTrack(int row, int ms)
{
    selectedTrack = row;
    selectedFrame = ms;
    if(ms >= 0) SetTime(ms);
    RefreshInspector();
    auto* item = regionTree->currentItem();
    retarget->setEnabled(Track() && item && regions[item->data(0, Qt::UserRole).toInt()].available);
    RefreshPreview();
}

void LightingEditor::SetTime(int ms)
{
    StopPreview();
    time = std::clamp(ms, 0, Scene().duration);
    elapsedTime = time;
    RefreshPreview();
}

void LightingEditor::RefreshInspector()
{
    const auto* track = Track();
    const bool keyframes = track && track->pattern.effect == Lighting::Effect::Keyframes;
    const auto* key = keyframes ? Frame() : nullptr;
    const QSignalBlocker nameBlock(trackName), muteBlock(mute), audioBlock(audioTrack),
                         timeBlock(frameTime), levelBlock(frameLevel), curveBlock(curve);
    trackName->setText(track ? QString::fromStdString(track->name) : QString());
    trackName->setEnabled(track);
    mute->setEnabled(track);
    audioTrack->setEnabled(track);
    mute->setChecked(track && track->muted);
    audioTrack->setChecked(track && track->audio);
    addKey->setEnabled(keyframes && (track->frames.size() < Lighting::MaxFrames || key));
    patternButton->setEnabled(track);
    patternButton->setText(track ? "轨道效果 · " + EffectName(track->pattern.effect) : "轨道效果");
    removeTrack->setEnabled(track);
    trackUp->setEnabled(track && selectedTrack > 0);
    trackDown->setEnabled(track && selectedTrack + 1 < int(Scene().tracks.size()));
    if(track)
    {
        const auto& target = track->target;
        auto lookup = target;
        if(lookup.scope == Lighting::Scope::Pixels) lookup.scope = Lighting::Scope::Zone;
        auto region = std::find_if(regions.begin(), regions.end(), [&](const auto& item) { return SameRegion(item.target, lookup); });
        auto name = region == regions.end() ? QString("区域未连接") : region->name;
        if(target.scope == Lighting::Scope::Pixels) name += QString(" · %1 颗灯珠").arg(target.pixels.size());
        trackTarget->setText(name);
    }
    else
    {
        trackTarget->setText("选中轨道以编辑");
    }
    frameTime->setMaximum(Scene().duration);
    frameTime->setValue(key ? key->time : 0);
    frameLevel->setValue(key ? key->level : 0);
    curve->setCurrentIndex(key ? int(key->curve) : -1);
    frameTime->setEnabled(key);
    frameLevel->setEnabled(key);
    frameColor->setEnabled(key);
    curve->setEnabled(key);
    removeKey->setEnabled(key);
    if(key)
    {
        QColor color = Color(key->color);
        frameColor->setText(color.name().toUpper());
        frameColor->setStyleSheet(QString("background: %1; color: %2").arg(color.name(), color.lightness() > 135 ? "#101723" : "#FFFFFF"));
    }
    else
    {
        frameColor->setText("选色…");
        frameColor->setStyleSheet({});
    }
}

void LightingEditor::TogglePreview()
{
    if(playing)
    {
        elapsedTime = previewPosition.Position(previewClock.elapsed());
        time = Lighting::Playhead(Scene(), elapsedTime);
        StopPreview();
        RefreshPreview();
        return;
    }
    if(time >= Scene().duration) elapsedTime = time = 0;
    playing = true;
    previewClock.restart();
    previewPosition.Reset(0, elapsedTime);
    previewPosition.SetSpeed(playbackSpeed, 0);
    play->setText("暂停预览");
    timer->start();
}

void LightingEditor::StopPreview()
{
    playing = false;
    timer->stop();
    play->setText("预览播放");
}

void LightingEditor::AddTrack(bool usePixels)
{
    auto* item = regionTree->currentItem();
    if(!item || Scene().tracks.size() >= Lighting::MaxTracks) return;
    const auto& region = regions[item->data(0, Qt::UserRole).toInt()];
    if(!region.available || (usePixels && (!preview->selectable || preview->selected.isEmpty()))) return;
    Lighting::Track track;
    track.target = region.target;
    track.name = region.name.toStdString();
    if(usePixels)
    {
        track.target.scope = Lighting::Scope::Pixels;
        track.target.segment.clear();
        track.target.pixels.assign(preview->selected.begin(), preview->selected.end());
        std::sort(track.target.pixels.begin(), track.target.pixels.end());
        track.name = (region.name + " · 自选灯珠").toStdString();
    }
    track.frames.push_back({});
    Remember();
    Scene().tracks.push_back(std::move(track));
    selectedTrack = int(Scene().tracks.size()) - 1;
    selectedFrame = 0;
    SetTime(0);
    FinishEdit();
}

void LightingEditor::AddPreset(Lighting::Effect effect)
{
    if(scenes.size() >= Lighting::MaxScenes) return;
    Lighting::Scene scene;
    scene.name = EffectName(effect).toStdString();
    auto pattern = Lighting::Preset(effect);
    scene.duration = std::max(1000, pattern.period * (effect == Lighting::Effect::Breathing ? 2 : 1));
    auto name = EffectName(effect);
    bool keyboardOnly = effect == Lighting::Effect::Reactive || effect == Lighting::Effect::Ripple;
    for(auto group : {Lighting::Group::Case, Lighting::Group::Keyboard})
    {
        if(keyboardOnly && group != Lighting::Group::Keyboard) continue;
        Lighting::Track track;
        track.name = (GroupName(group) + " · " + name).toStdString();
        track.target.group = group;
        track.frames.push_back({});
        track.pattern = pattern;
        scene.tracks.push_back(std::move(track));
    }
    Remember();
    scenes.push_back(std::move(scene));
    SelectScene(int(scenes.size()) - 1);
    if(keyboardOnly) regionTree->setCurrentItem(regionTree->topLevelItem(1));
    TogglePreview();
}

void LightingEditor::EditPattern()
{
    auto* track = Track();
    if(!track) return;
    Lighting::Pattern current = track->pattern;
    QDialog dialog(this);
    dialog.setWindowTitle("轨道效果");
    auto* form = new QFormLayout(&dialog);
    auto* type = new QComboBox(&dialog);
    for(const auto& name : effectNames) type->addItem(name);
    type->setCurrentIndex(int(current.effect));
    form->addRow("效果", type);
    auto* period = new QSpinBox(&dialog);
    period->setRange(100, Lighting::MaxDuration);
    period->setSingleStep(100);
    period->setSuffix(" ms");
    form->addRow("周期 / 衰减时间", period);
    auto* level = new QSpinBox(&dialog);
    level->setRange(0, 100);
    level->setSuffix(" %");
    form->addRow("亮度", level);
    auto* width = new QSpinBox(&dialog);
    width->setRange(1, 100);
    width->setSuffix(" %");
    form->addRow("波峰宽度 / 星光密度", width);
    auto* direction = new QComboBox(&dialog);
    direction->addItems({"向右", "向左", "向下", "向上"});
    form->addRow("方向", direction);
    auto* rainbow = new QCheckBox("彩虹色谱", &dialog);
    form->addRow(rainbow);
    auto* primary = new QPushButton(&dialog);
    auto* secondaryColor = new QPushButton(&dialog);
    form->addRow("主色", primary);
    form->addRow("辅色", secondaryColor);
    auto refreshColors = [&]()
    {
        primary->setText(Color(current.color).name().toUpper());
        secondaryColor->setText(Color(current.secondary).name().toUpper());
    };
    auto refresh = [&]()
    {
        using Lighting::Effect;
        auto effect = current.effect;
        bool patterned = effect != Effect::Keyframes;
        bool fixed = effect == Effect::Static || effect == Effect::AudioMeter || effect == Effect::Ambient;
        bool spatial = effect == Effect::Wave || effect == Effect::Wheel || effect == Effect::AudioMeter;
        bool colorful = patterned && effect != Effect::Spectrum && effect != Effect::Ambient;
        period->setValue(current.period);
        level->setValue(current.level);
        width->setValue(current.width);
        direction->setCurrentIndex(int(current.direction));
        rainbow->setChecked(current.rainbow);
        period->setEnabled(patterned && !fixed);
        level->setEnabled(patterned);
        width->setEnabled(effect == Effect::Wave || effect == Effect::Wheel || effect == Effect::Starlight || effect == Effect::Ripple);
        direction->setEnabled(spatial);
        rainbow->setEnabled(effect == Effect::Wave || effect == Effect::Wheel);
        primary->setEnabled(colorful);
        secondaryColor->setEnabled(colorful && effect != Effect::Static);
        refreshColors();
    };
    connect(type, &QComboBox::currentIndexChanged, &dialog, [&](int index)
    {
        current = Lighting::Preset(Lighting::Effect(index));
        refresh();
    });
    auto chooseColor = [&](RGBColor& color)
    {
        auto selection = QColorDialog::getColor(Color(color), &dialog, "选择轨道颜色");
        if(!selection.isValid()) return;
        color = ToRGBColor(selection.red(), selection.green(), selection.blue());
        if(rainbow->isEnabled()) rainbow->setChecked(false);
        refreshColors();
    };
    connect(primary, &QPushButton::clicked, &dialog, [&]() { chooseColor(current.color); });
    connect(secondaryColor, &QPushButton::clicked, &dialog, [&]() { chooseColor(current.secondary); });
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    form->addRow(buttons);
    refresh();
    if(dialog.exec() != QDialog::Accepted || !Track()) return;
    current.period = period->value();
    current.level = level->value();
    current.width = width->value();
    current.direction = Lighting::Direction(direction->currentIndex());
    current.rainbow = rainbow->isChecked();
    Remember();
    Track()->pattern = current;
    FinishEdit();
}

void LightingEditor::AddFrame(int row, int ms)
{
    if(row < 0 || row >= int(Scene().tracks.size())) return;
    auto& track = Scene().tracks[row];
    if(track.pattern.effect != Lighting::Effect::Keyframes) return;
    auto next = std::lower_bound(track.frames.begin(), track.frames.end(), ms,
                                 [](const auto& key, int pos) { return key.time < pos; });
    if(next != track.frames.end() && next->time == ms)
    {
        SelectTrack(row, ms);
        return;
    }
    if(track.frames.size() >= Lighting::MaxFrames) return;
    Lighting::Frame key;
    if(!track.frames.empty()) key = next == track.frames.begin() ? *next : *std::prev(next);
    key.time = ms;
    Remember();
    Lighting::SetFrame(track, key);
    selectedTrack = row;
    selectedFrame = ms;
    SetTime(ms);
    FinishEdit();
}

void LightingEditor::RetargetTrack()
{
    auto* item = regionTree->currentItem();
    auto* track = Track();
    if(!item || !track) return;
    const auto& region = regions[item->data(0, Qt::UserRole).toInt()];
    if(!region.available) return;
    auto target = region.target;
    if(preview->selectable && !preview->selected.isEmpty())
    {
        target.scope = Lighting::Scope::Pixels;
        target.segment.clear();
        target.pixels.assign(preview->selected.begin(), preview->selected.end());
        std::sort(target.pixels.begin(), target.pixels.end());
    }
    if(SameRegion(track->target, target) && track->target.pixels == target.pixels) return;
    Remember();
    track->target = std::move(target);
    FinishEdit();
}

void LightingEditor::MoveFrame(int row, int from, int to)
{
    if(row < 0 || row >= int(Scene().tracks.size()) || from == to) return;
    auto& track = Scene().tracks[row];
    auto source = std::find_if(track.frames.begin(), track.frames.end(), [=](const auto& key) { return key.time == from; });
    if(source == track.frames.end()) return;
    if(std::any_of(track.frames.begin(), track.frames.end(), [=](const auto& key) { return key.time == to; }))
    {
        SetTime(from);
        RefreshInspector();
        return;
    }
    auto frame = *source;
    frame.time = to;
    Remember();
    Lighting::SetFrame(track, frame, from);
    selectedTrack = row;
    selectedFrame = to;
    SetTime(to);
    FinishEdit();
}

void LightingEditor::ApplyFrame(Lighting::Frame frame)
{
    Remember();
    Lighting::SetFrame(*Track(), frame);
    FinishEdit();
}

void LightingEditor::MoveTrack(int direction)
{
    int row = selectedTrack + direction;
    if(!Track() || row < 0 || row >= int(Scene().tracks.size())) return;
    Remember();
    std::swap(Scene().tracks[selectedTrack], Scene().tracks[row]);
    selectedTrack = row;
    FinishEdit();
}

void LightingEditor::SetDevices(std::vector<Lighting::Device> updated)
{
    devices = std::move(updated);
    RebuildRegions();
    RefreshInspector();
    RebuildPreview();
}

void LightingEditor::RebuildRegions()
{
    auto* previous = regionTree->currentItem();
    std::optional<Lighting::Target> selection;
    if(previous) selection = regions[previous->data(0, Qt::UserRole).toInt()].target;
    const QSignalBlocker blocker(regionTree);
    regionTree->clear();
    regions.clear();
    QTreeWidgetItem* current = nullptr;
    auto append = [&](QTreeWidgetItem* parent, const Lighting::Target& target, const QString& name, bool available, const QString& note)
    {
        auto* item = parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(regionTree);
        item->setText(0, name + note);
        item->setToolTip(0, name + note);
        item->setData(0, Qt::UserRole, int(regions.size()));
        if(!available) item->setForeground(0, QBrush(secondary));
        regions.push_back({target, name, available});
        if(selection && SameRegion(*selection, target)) current = item;
        return item;
    };
    for(int i = 0; i < 3; ++i)
    {
        auto group = Lighting::Group(i);
        Lighting::Target target;
        target.group = group;
        auto* groupItem = append(nullptr, target, GroupName(group), true, {});
        for(const auto& device : devices)
        {
            if(device.group != group) continue;
            target.scope = Lighting::Scope::Device;
            target.device = device.key;
            target.zone.clear();
            target.segment.clear();
            auto* deviceItem = append(groupItem, target, QString::fromStdString(device.name),
                                      device.direct, device.direct ? QString() : QString(" · 无 Direct"));
            for(const auto& zone : device.zones)
            {
                target.scope = Lighting::Scope::Zone;
                target.zone = zone.key;
                target.segment.clear();
                auto* zoneItem = append(deviceItem, target, QString::fromStdString(zone.name), device.direct && zone.count > 0,
                                        QString(" · %1").arg(zone.count));
                for(const auto& segment : zone.segments)
                {
                    target.scope = Lighting::Scope::Segment;
                    target.segment = segment.key;
                    append(zoneItem, target, QString::fromStdString(segment.name), device.direct && segment.count > 0,
                           QString(" · %1").arg(segment.count));
                }
            }
            if(device.zones.size() <= 3) deviceItem->setExpanded(true);
        }
        groupItem->setExpanded(true);
    }
    if(!current) preview->selected.clear();
    regionTree->setCurrentItem(current ? current : regionTree->topLevelItem(0));
}

void LightingEditor::RebuildPreview()
{
    previewLayers.clear();
    for(const auto& device : devices)
    {
        previewLayers.push_back(device.direct ? Lighting::Compile(Scene(), device) : std::vector<Lighting::Layer>{});
    }
    preview->cells.clear();
    preview->selectable = false;
    preview->overview = true;
    preview->zoneStart = 0;
    auto* item = regionTree->currentItem();
    addRegion->setEnabled(false);
    addPixels->setEnabled(false);
    retarget->setEnabled(false);
    retarget->setText("更换轨道区域");
    if(item)
    {
        const auto& region = regions[item->data(0, Qt::UserRole).toInt()];
        const auto& target = region.target;
        addRegion->setEnabled(region.available && Scene().tracks.size() < Lighting::MaxTracks);
        retarget->setEnabled(region.available && Track());
        auto device = std::find_if(devices.begin(), devices.end(), [&](const auto& data) { return data.key == target.device; });
        if(device != devices.end())
        {
            preview->overview = false;
            auto zone = std::find_if(device->zones.begin(), device->zones.end(), [&](const auto& data) { return data.key == target.zone; });
            auto leds = Lighting::Resolve(target, *device);
            auto addCell = [&](unsigned int led, int x, int y, bool inside)
            {
                QString label = QString::fromStdString(device->leds[led]);
                if(label.isEmpty()) label = QString::number(led + 1);
                preview->cells.push_back({int(led), x, y, label, inside});
            };
            if(zone != device->zones.end())
            {
                preview->selectable = region.available;
                preview->zoneStart = int(zone->start);
                const auto& matrix = zone->matrix;
                if(matrix.width && matrix.height && matrix.map.size() == size_t(matrix.width) * matrix.height)
                {
                    preview->columns = int(matrix.width);
                    preview->rows = int(matrix.height);
                    for(size_t index = 0; index < matrix.map.size(); ++index)
                    {
                        unsigned int offset = matrix.map[index];
                        if(offset >= zone->count || size_t(zone->start) + offset >= device->leds.size()) continue;
                        unsigned int led = zone->start + offset;
                        addCell(led, int(index % matrix.width), int(index / matrix.width),
                                std::binary_search(leds.begin(), leds.end(), led));
                    }
                }
            }
            if(preview->cells.empty())
            {
                preview->columns = std::min(24, std::max(1, int(std::ceil(std::sqrt(3.5 * leds.size())))));
                preview->rows = (int(leds.size()) + preview->columns - 1) / preview->columns;
                for(size_t i = 0; i < leds.size(); ++i) addCell(leds[i], int(i) % preview->columns, int(i) / preview->columns, true);
            }
            // Keep selections from a previous scan only if those LEDs are still in the region.
            for(auto marked = preview->selected.begin(); marked != preview->selected.end();)
            {
                if(std::binary_search(leds.begin(), leds.end(), *marked + preview->zoneStart)) ++marked;
                else marked = preview->selected.erase(marked);
            }
        }
    }
    if(preview->selectable) preview->selectionChanged();
    else if(preview->overview) regionInfo->setText("选择整组设备，或展开设备查看分区。");
    else regionInfo->setText("选择设备下的分区，再拖动以选择灯珠或按键。");
    RefreshPreview();
}

void LightingEditor::RefreshPreview()
{
    const bool seekToEnd = !playing && time == Scene().duration;
    timeLabel->setText(Time(time));
    timeline->time = time;
    timeline->track = selectedTrack;
    timeline->frame = selectedFrame;
    timeline->update();
    if(preview->overview)
    {
        preview->count.fill(0);
        for(auto& colors : preview->groupColors) colors.clear();
        for(size_t i = 0; i < devices.size(); ++i)
        {
            const auto& device = devices[i];
            if(!device.direct) continue;
            int group = int(device.group);
            ++preview->count[group];
            Lighting::Pixels colors(device.leds.size());
            Lighting::Render(colors, Scene(), previewLayers[i], elapsedTime, master, audioAvailable ? audio : master, inputs, seekToEnd);
            for(const auto& pixel : colors)
            {
                preview->groupColors[group].push_back(pixel.value_or(0));
            }
        }
        for(int group = 0; group < 3; ++group)
        {
            if(preview->count[group] != 0) continue;
            Lighting::Device example;
            example.group = Lighting::Group(group);
            example.leds.resize(16);
            Lighting::Pixels colors(16);
            Lighting::Render(colors, Scene(), Lighting::Compile(Scene(), example), elapsedTime, master,
                             audioAvailable ? audio : master, inputs, seekToEnd);
            for(const auto& pixel : colors) preview->groupColors[group].push_back(pixel.value_or(0));
        }
    }
    else
    {
        auto* item = regionTree->currentItem();
        const auto& target = regions[item->data(0, Qt::UserRole).toInt()].target;
        auto device = std::find_if(devices.begin(), devices.end(), [&](const auto& data) { return data.key == target.device; });
        if(device != devices.end())
        {
            preview->pixels.resize(device->leds.size());
            Lighting::Render(preview->pixels, Scene(), previewLayers[device - devices.begin()], elapsedTime, master,
                             audioAvailable ? audio : master, inputs, seekToEnd);
        }
    }
    preview->update();
}

void LightingEditor::SetPlaybackStatus(const QString& name, bool matched, double brightness, double audioLevel, bool hasAudio)
{
    stop->setEnabled(!name.isEmpty());
    outputStatus->setText(name.isEmpty() ? "仅屏幕预览" : (matched ? "输出中 · " + name.left(16) : "等待匹配的设备或轨道"));
    outputStatus->setToolTip(name);
    const bool changed = master != brightness || audio != audioLevel || audioAvailable != hasAudio;
    master = brightness;
    audio = audioLevel;
    audioAvailable = hasAudio;
    if(changed && isVisible()) RefreshPreview();
}

void LightingEditor::SetInputs(const Lighting::Inputs& value)
{
    inputs = value;
}
