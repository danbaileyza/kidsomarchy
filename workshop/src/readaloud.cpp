#include "readaloud.h"

#include <QRegularExpression>
#include <QTextToSpeech>

ReadAloud::ReadAloud(const QStringList &engines, QObject *parent) : QObject(parent) {
    const auto installed = QTextToSpeech::availableEngines();
    for (const auto &name : engines) {
        if (!installed.contains(name)) continue;
        // A plugin can be present while its engine isn't (Flite's plugin
        // without the Flite library): it then reports an error at once.
        auto *tts = new QTextToSpeech(name, this);
        if (tts->state() == QTextToSpeech::Error) {
            delete tts;
            continue;
        }
        m_tts = tts;
        m_engine = name;
        // A little slower than normal, for young listeners.
        m_tts->setRate(-0.15);
        connect(m_tts, &QTextToSpeech::stateChanged, this, &ReadAloud::changed);
        break;
    }
}

bool ReadAloud::speaking() const {
    return m_tts && m_tts->state() == QTextToSpeech::Speaking;
}

void ReadAloud::setAutoRead(bool on) {
    if (on == m_autoRead) return;
    m_autoRead = on;
    if (!on) stop();
    emit changed();
}

void ReadAloud::say(const QString &text) {
    if (!m_tts) return;
    const auto words = speakable(text);
    if (words.isEmpty()) return;
    m_tts->stop();
    m_tts->say(words);
}

void ReadAloud::stop() {
    if (m_tts) m_tts->stop();
}

void ReadAloud::replied(const QString &text) {
    if (m_autoRead) say(text);
}

QString ReadAloud::speakable(const QString &text) {
    QString out;
    for (const char32_t c : text.toUcs4()) {
        const auto category = QChar::category(c);
        // Emoji and other pictures, their joiners and variation selectors.
        if (category == QChar::Symbol_Other || c == 0x200D || (c >= 0xFE00 && c <= 0xFE0F) || (c >= 0x1F1E6 && c <= 0x1F1FF))
            continue;
        out += QString::fromUcs4(&c, 1);
    }
    // Markdown bold and stray asterisks aren't words either.
    out.remove(QStringLiteral("*"));
    static const QRegularExpression spaces(QStringLiteral("[ \\t]+"));
    return out.replace(spaces, QStringLiteral(" ")).trimmed();
}
