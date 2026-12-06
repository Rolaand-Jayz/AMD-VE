#pragma once

#include <QStyledItemDelegate>

namespace studio {

// Item data roles used by the media list.
enum MediaRole {
    RoleClipId = Qt::UserRole + 1,
    RoleMeta,         // QString "1920×1080 · 29.97 fps · 0:42"
    RoleThumb,        // QImage
    RoleStatus,       // QString badge text
    RoleStatusKind,   // int, see StatusKind
    RoleProgress,     // double 0..1, < 0 = none
};

enum class StatusKind { None = 0, Info, Busy, Success, Error };

// Card-style row: thumbnail, name, metadata, status badge, progress line.
class MediaItemDelegate final : public QStyledItemDelegate {
    Q_OBJECT
  public:
    using QStyledItemDelegate::QStyledItemDelegate;
    void paint(QPainter* painter, const QStyleOptionViewItem& option,
               const QModelIndex& index) const override;
    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override;
};

}  // namespace studio
