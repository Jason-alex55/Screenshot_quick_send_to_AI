// SPDX-License-Identifier: GPL-3.0-or-later
// SPDX-FileCopyrightText: 2026 AIShot Contributors

#include "translationpolicy.h"

#include <QRegularExpression>

namespace translate {

QString translationDomain(const QVector<QPair<int, QString>>& items)
{
    QString sample;
    for (const auto& item : items) {
        if (sample.size() < 8192) sample += item.second.left(512) + QLatin1Char('\n');
    }
    static const QRegularExpression jobs(QStringLiteral(
      R"((?i)\b(vacanc(?:y|ies)|careers?|résumé|hiring|job openings?|apply now|applicants?|recruitment)\b|招聘|应聘|职位)"));
    static const QRegularExpression shopping(QStringLiteral(
      R"((?i)\b(cart|coupon|checkout|promo\s+code|discount|subtotal)\b|优惠券|购物车|结算)"));
    static const QRegularExpression settings(QStringLiteral(
      R"((?i)\b(settings|preferences|cancel|reset|save changes|toolbar|options|sign in|sign out)\b|设置|选项|取消|保存|登录|設定|キャンセル)"));
    // Short lines alone are not evidence of a settings dialog. Avoid
    // forcing a meaning if the selection includes unrelated panels.
    const bool job = jobs.match(sample).hasMatch();
    const bool order = shopping.match(sample).hasMatch();
    const bool ui = settings.match(sample).hasMatch();
    if (int(job) + int(order) + int(ui) == 1) {
        if (job) return QStringLiteral("recruitment");
        if (order) return QStringLiteral("checkout");
        return QStringLiteral("software UI");
    }
    return QStringLiteral("general");
}

QString translateLabel(const QString& source, const QString& direction, const QString& domain)
{
    if (source.size() > 32) return {};
    const QString key = source.simplified().toLower();
    if (direction == QStringLiteral("en-zh")) {
        if (key == QStringLiteral("apply now") && domain == QStringLiteral("recruitment"))
            return QStringLiteral("立即申请");
        if (key == QStringLiteral("apply")) {
            if (domain == QStringLiteral("recruitment")) return QStringLiteral("申请");
            if (domain == QStringLiteral("checkout")) return QStringLiteral("使用");
            if (domain == QStringLiteral("software UI")) return QStringLiteral("应用");
        }
    }
    if (domain != QStringLiteral("software UI")) return {};
    struct Label { QString zh, en, ja; };
    static const Label labels[] = {
        { "打开设置", "Open Settings", "設定を開く" },
        { "设置", "Settings", "設定" }, { "保存", "Save", "保存" },
        { "取消", "Cancel", "キャンセル" }, { "关闭", "Close", "閉じる" },
        { "重置", "Reset", "リセット" }, { "搜索", "Search", "検索" },
        { "登录", "Sign in", "ログイン" }, { "退出登录", "Sign out", "ログアウト" },
        { "复制", "Copy", "コピー" }, { "粘贴", "Paste", "貼り付け" },
        { "撤销", "Undo", "元に戻す" }, { "重做", "Redo", "やり直す" },
        { "另存为", "Save as", "名前を付けて保存" },
        { "保存更改", "Save changes", "変更を保存" },
        { "恢复默认设置", "Restore defaults", "既定値に戻す" }
    };
    for (const auto& label : labels) {
        if (direction == "en-zh" && key == label.en.toLower()) return label.zh;
        if (direction == "zh-en" && key == label.zh) return label.en;
        if (direction == "zh-ja" && key == label.zh) return label.ja;
        if (direction == "ja-zh" && key == label.ja) return label.zh;
    }
    return {};
}

ProtectedText::ProtectedText(const QString& text)
{
    // Even entries are prose. Odd entries must survive translation verbatim.
    static const QRegularExpression pattern(QStringLiteral(
      R"rx((?imx)
        ^\h*(?:(?:const|let|var|def|class|import|return|function)\h+[\w.$]+[^\r\n]*[=;:({][^\r\n]*|
                (?:from\h+[\w.]+\h+import|import)\h+[\w.*]+|
                [\w.]+\h*=\h*[^;\r\n]+;)\h*$ |
        "(?:[a-z]:[\\/]|\\\\|/)[^"\r\n]+" |
        \x60[^\x60\r\n]+\x60 |
        (?:https?://|www\.)[^\s<>"，。！？、；：）]+(?<![.,;!?]) |
        [\w.+-]+@[\w.-]+\.[a-z]{2,} |
        (?:[a-z]:[\\/]|\\\\|(?:\.{0,2}|~)/(?=[\w.-]+/))[^\s<>"，。！？、；：）]+(?<![.,;!?]) |
        (?<![\w])(?:(?:ctrl|alt|shift|win|cmd|command|option|meta)\h*\+\h*)+(?:[a-z0-9]+|[+\-=/]) |
        (?:\$\{[\w.]+\}|\{\{[\w.]+\}\}|\{[\w.]+\}|%[0-9]+|%[sdif]) |
        \b[a-z_]\w*(?:::\w+|\.\w+)*\([^\r\n()]{0,80}\) |
        \b[a-z]\w*_\w+\b | \b[\w-]+\.(?:exe|dll|json|ini|cpp|py|js|txt|png|pdf|zip)\b |
        \b(?:AIShot|DeepSeek|ChatGPT|GitHub|OpenAI|Windows|macOS|iOS|Android)\b
      )rx"));
    int start = 0;
    auto matches = pattern.globalMatch(text);
    while (matches.hasNext()) {
        const auto match = matches.next();
        parts.append(text.mid(start, match.capturedStart() - start));
        parts.append(match.captured());
        start = match.capturedEnd();
    }
    parts.append(text.mid(start));
}

QString ProtectedText::prose() const
{
    QStringList out;
    for (int i = 0; i < parts.size(); i += 2) out.append(parts[i]);
    return out.join(QLatin1Char(' '));
}

static QString marker(int index)
{
    return QStringLiteral("[[AISHOT_%1]]").arg(index);
}

QString ProtectedText::masked() const
{
    QString out;
    for (int i = 0; i < parts.size(); ++i)
        out += i % 2 ? marker(i / 2) : parts[i];
    return out;
}

QString ProtectedText::restore(const QString& output) const
{
    QString restored = output;
    for (int i = 1; i < parts.size(); i += 2) {
        const QString token = marker(i / 2);
        if (restored.count(token) != 1) return {};
        restored.replace(token, parts[i]);
    }
    if (restored.contains(QStringLiteral("[[AISHOT_"))) return {};
    return restored.trimmed();
}

} // namespace translate
