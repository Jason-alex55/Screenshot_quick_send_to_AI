// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#pragma once

#include <QStringList>
#include <QVector>

namespace translate {

QString translationDomain(const QVector<QPair<int, QString>>& items);
QString translateLabel(const QString& source, const QString& direction, const QString& domain);

struct ProtectedText
{
    explicit ProtectedText(const QString& text);
    QString prose() const;
    QString masked() const;
    QString restore(const QString& output) const;
    QStringList parts;
};

} // namespace translate
