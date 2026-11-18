// SPDX-License-Identifier: GPL-3.0-or-later
#include "gui/ResultSet.h"

#include <QObject>

namespace bd {

QString ResultSet::text(const Hit& hit, std::size_t maxChars) const {
    if (!source) {
        return {};
    }
    if (type == Type::Strings) {
        return QString::fromStdString(stringHitText(*source, hit, strings, maxChars));
    }
    return QString::fromStdString(bitsText(*source, hit.pos, hit.bits, maxChars));
}

QString ResultSet::info(const Hit& hit) const {
    switch (hit.kind) {
    case HitAscii:
        return QObject::tr("ASCII");
    case HitBcd:
        return strings.bcd.swapNibbles ? QObject::tr("TBCD") : QObject::tr("BCD");
    default: {
        QString s = hit.count == 0 ? QObject::tr("exact") : QObject::tr("%1 bit errors").arg(hit.count);
        if (hit.flags & HitInverted) {
            s += QObject::tr(", inverted");
        }
        return s;
    }
    }
}

} // namespace bd
