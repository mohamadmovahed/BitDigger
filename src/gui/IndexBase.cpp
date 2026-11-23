// SPDX-License-Identifier: GPL-3.0-or-later
#include "gui/IndexBase.h"

#include <QSettings>

namespace bd {

namespace {
int& base() {
    static int b = QSettings().value("view/indexBase", 1).toInt() == 0 ? 0 : 1;
    return b;
}
} // namespace

int indexBase() {
    return base();
}

void setIndexBase(int b) {
    base() = b == 0 ? 0 : 1;
    QSettings().setValue("view/indexBase", base());
}

} // namespace bd
