// SPDX-License-Identifier: GPL-3.0-or-later
#include "gui/ResultSet.h"

#include "core/Analysis.h"

#include <QObject>

namespace bd {

QString ResultSet::text(const Hit& hit, std::size_t maxChars) const {
    if (!source) {
        return {};
    }
    if (type == Type::Strings) {
        return QString::fromStdString(stringHitText(*source, hit, strings, maxChars));
    }
    if (type == Type::Floats) {
        return QString::fromStdString(floatHitText(*source, hit, std::max<std::size_t>(4, maxChars / 12)));
    }
    if (type == Type::Diff) {
        const std::size_t half = maxChars / 2;
        const QString here = QString::fromStdString(bitsText(*source, hit.pos, hit.bits, half));
        if ((hit.flags & HitOnlyHere) || !other) {
            return here;
        }
        return here + QStringLiteral("  \u2260  ") +
               QString::fromStdString(bitsText(*other, hit.pos + otherOffset, hit.bits, half));
    }
    return QString::fromStdString(bitsText(*source, hit.pos, hit.bits, maxChars));
}

QString ResultSet::info(const Hit& hit) const {
    switch (hit.kind) {
    case HitFloat:
        return QObject::tr("%1 %2, %3 values")
            .arg((hit.flags & HitDouble) ? QStringLiteral("double") : QStringLiteral("float"),
                 (hit.flags & HitLittleEndian) ? QStringLiteral("LE") : QStringLiteral("BE"))
            .arg(hit.count);
    case HitDiff:
        return (hit.flags & HitOnlyHere) ? QObject::tr("only in this data")
                                         : QObject::tr("%n bit(s) differ", nullptr, static_cast<int>(hit.bits));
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
