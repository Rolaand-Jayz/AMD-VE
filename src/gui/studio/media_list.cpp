#include "media_list.hpp"

#include <algorithm>

#include <QPainter>
#include <QPainterPath>

#include "studio_theme.hpp"

namespace studio {

namespace {
constexpr int kRowH = 76;
constexpr int kThumbW = 104;
constexpr int kThumbH = 58;
}  // namespace

QSize MediaItemDelegate::sizeHint(const QStyleOptionViewItem& option, const QModelIndex&) const {
    return {option.rect.width() > 0 ? option.rect.width() : 260, kRowH};
}

void MediaItemDelegate::paint(QPainter* p, const QStyleOptionViewItem& option,
                              const QModelIndex& index) const {
    p->save();
    p->setRenderHint(QPainter::Antialiasing, true);
    const QRectF r = QRectF(option.rect).adjusted(8, 4, -8, -4);
    const bool selected = option.state & QStyle::State_Selected;
    const bool hovered = option.state & QStyle::State_MouseOver;

    QPainterPath card;
    card.addRoundedRect(r, 8, 8);
    if (selected) {
        p->fillPath(card, QColor(0x2a, 0x22, 0x1c));
        p->setPen(QPen(theme::color(theme::Role::Accent), 1.4));
        p->drawPath(card);
    } else if (hovered) {
        p->fillPath(card, QColor(0x22, 0x23, 0x28));
    }

    // Thumbnail
    const QRectF thumbRect(r.left() + 8, r.top() + (r.height() - kThumbH) / 2.0, kThumbW, kThumbH);
    QPainterPath thumbPath;
    thumbPath.addRoundedRect(thumbRect, 5, 5);
    p->fillPath(thumbPath, QColor(0x0e, 0x0f, 0x12));
    const QImage thumb = index.data(RoleThumb).value<QImage>();
    if (!thumb.isNull()) {
        p->save();
        p->setClipPath(thumbPath);
        const QSizeF scaled = QSizeF(thumb.size()).scaled(thumbRect.size(), Qt::KeepAspectRatioByExpanding);
        const QRectF target(thumbRect.center().x() - scaled.width() / 2.0,
                            thumbRect.center().y() - scaled.height() / 2.0, scaled.width(),
                            scaled.height());
        p->setRenderHint(QPainter::SmoothPixmapTransform, true);
        p->drawImage(target, thumb);
        p->restore();
    } else {
        p->setPen(theme::color(theme::Role::TextMuted));
        p->drawText(thumbRect, Qt::AlignCenter, QStringLiteral("…"));
    }

    // Text
    const double textLeft = thumbRect.right() + 10;
    const QRectF textArea(textLeft, r.top() + 8, r.right() - textLeft - 8, r.height() - 16);
    QFont nameFont = option.font;
    nameFont.setWeight(QFont::DemiBold);
    p->setFont(nameFont);
    p->setPen(theme::color(theme::Role::Text));
    const QFontMetrics nfm(nameFont);
    p->drawText(QRectF(textArea.left(), textArea.top(), textArea.width(), nfm.height()),
                Qt::AlignLeft | Qt::AlignVCenter,
                nfm.elidedText(index.data(Qt::DisplayRole).toString(), Qt::ElideMiddle,
                               static_cast<int>(textArea.width())));

    QFont small = option.font;
    small.setPointSizeF(small.pointSizeF() * 0.86);
    p->setFont(small);
    const QFontMetrics sfm(small);
    p->setPen(theme::color(theme::Role::TextMuted));
    p->drawText(QRectF(textArea.left(), textArea.top() + nfm.height() + 2, textArea.width(),
                       sfm.height()),
                Qt::AlignLeft | Qt::AlignVCenter,
                sfm.elidedText(index.data(RoleMeta).toString(), Qt::ElideRight,
                               static_cast<int>(textArea.width())));

    // Status badge
    const QString status = index.data(RoleStatus).toString();
    const auto kind = static_cast<StatusKind>(index.data(RoleStatusKind).toInt());
    if (!status.isEmpty()) {
        QColor c = theme::color(theme::Role::TextMuted);
        switch (kind) {
            case StatusKind::Info: c = theme::color(theme::Role::PreviewRange); break;
            case StatusKind::Busy: c = theme::color(theme::Role::Accent); break;
            case StatusKind::Success: c = theme::color(theme::Role::Success); break;
            case StatusKind::Error: c = theme::color(theme::Role::Danger); break;
            case StatusKind::None: break;
        }
        const double w = sfm.horizontalAdvance(status) + 14.0;
        const QRectF badge(textArea.left(), textArea.bottom() - sfm.height() - 4, w,
                           sfm.height() + 4);
        QColor bg = c;
        bg.setAlpha(40);
        p->setPen(Qt::NoPen);
        p->setBrush(bg);
        p->drawRoundedRect(badge, badge.height() / 2, badge.height() / 2);
        p->setPen(c);
        p->drawText(badge, Qt::AlignCenter, status);
    }

    // Progress line along the bottom of the card
    const double progress = index.data(RoleProgress).isValid() ? index.data(RoleProgress).toDouble()
                                                               : -1.0;
    if (progress >= 0.0) {
        const QRectF track(r.left() + 8, r.bottom() - 4, r.width() - 16, 2.5);
        p->setPen(Qt::NoPen);
        p->setBrush(QColor(0x33, 0x36, 0x3c));
        p->drawRoundedRect(track, 1.2, 1.2);
        p->setBrush(theme::color(theme::Role::Accent));
        p->drawRoundedRect(QRectF(track.left(), track.top(),
                                  track.width() * std::clamp(progress, 0.0, 1.0), track.height()),
                           1.2, 1.2);
    }
    p->restore();
}

}  // namespace studio
