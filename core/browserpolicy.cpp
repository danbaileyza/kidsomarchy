#include "browserpolicy.h"

#include <QCryptographicHash>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>

namespace {

// A list setting must be an array of strings. Anything else is refused, so a
// typo like "block_groups": "youtube" can't quietly become "block nothing".
bool stringList(const QJsonValue &value, QStringList *out) {
    if (!value.isArray()) return false;
    QStringList list;
    for (const auto &v : value.toArray()) {
        if (!v.isString()) return false;
        list << v.toString();
    }
    *out = list;
    return true;
}

QStringList strings(const QJsonValue &value) {
    QStringList out;
    for (const auto &v : value.toArray()) out << v.toString();
    return out;
}

bool fail(QString *error, const QString &message) {
    if (error) *error = message;
    return false;
}

} // namespace

bool BrowserSettings::validHost(const QString &host) {
    // A bare host name like "pbskids.org". Chromium's filter treats it as
    // that host and its subdomains. No schemes, paths, ports or wildcards.
    static const QRegularExpression pattern(QStringLiteral("\\A(?=.{1,253}\\z)([a-z0-9]([a-z0-9-]{0,61}[a-z0-9])?\\.)+[a-z]{2,63}\\z"));
    return pattern.match(host).hasMatch();
}

bool BrowserSettings::parse(const QJsonObject &o, BrowserSettings &result, QString *error) {
    // Work on a copy, so a rejected setting leaves `result` as it was.
    BrowserSettings out = result;
    if (o.contains("mode")) {
        const auto mode = o.value("mode").toString();
        if (mode != "blocklist" && mode != "allowlist") return fail(error, "browser.mode must be blocklist or allowlist");
        out.mode = mode;
    }
    for (const auto &[name, list] : {std::pair{"block_groups", &out.blockGroups}, std::pair{"extra_block", &out.extraBlock},
                                     std::pair{"allow", &out.allow}}) {
        if (o.contains(name) && !stringList(o.value(name), list))
            return fail(error, QStringLiteral("browser.%1 must be a list of names").arg(name));
    }
    for (const auto &host : out.extraBlock + out.allow)
        if (!validHost(host)) return fail(error, QStringLiteral("'%1' is not a plain site name like example.org").arg(host));
    result = out;
    return true;
}

bool BrowserPolicy::load(const QString &path, QString *error) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return fail(error, QStringLiteral("cannot read %1").arg(path));
    const auto doc = QJsonDocument::fromJson(file.readAll());
    if (!doc.isObject()) return fail(error, QStringLiteral("%1 is not valid JSON").arg(path));
    return loadJson(doc.object(), error);
}

bool BrowserPolicy::loadJson(const QJsonObject &root, QString *error) {
    m_policy = root.value("policy").toObject();
    m_allowedUnpacked = strings(root.value("allowed_unpacked_extensions"));
    m_groups = root.value("block_groups").toObject();
    m_starter = strings(root.value("starter_allowlist"));
    m_siteInfo = root.value("site_info").toObject();
    if (m_policy.isEmpty() || m_groups.isEmpty()) return fail(error, "browser policy data is missing 'policy' or 'block_groups'");
    return true;
}

QString BrowserPolicy::groupLabel(const QString &group) const {
    return m_groups.value(group).toObject().value("label").toString();
}

QString BrowserPolicy::unpackedExtensionId(const QString &path) {
    // An extension whose manifest carries a public "key" keeps the id derived
    // from that key wherever it's loaded from; otherwise the id comes from
    // its folder path. Omarchy's bundled extensions all carry a key.
    QByteArray input = path.toUtf8();
    QFile manifest(path + "/manifest.json");
    if (manifest.open(QIODevice::ReadOnly)) {
        const auto key = QJsonDocument::fromJson(manifest.readAll()).object().value("key").toString();
        if (!key.isEmpty()) input = QByteArray::fromBase64(key.toLatin1());
    }
    const auto hash = QCryptographicHash::hash(input, QCryptographicHash::Sha256).left(16).toHex();
    QString id;
    for (const char c : hash) id += QChar('a' + QByteArray(1, c).toInt(nullptr, 16));
    return id;
}

QJsonObject BrowserPolicy::render(const BrowserSettings &settings, QString *error) const {
    QStringList blocked;
    for (const auto &group : settings.blockGroups) {
        if (!m_groups.contains(group)) {
            fail(error, QStringLiteral("unknown block group '%1' (known: %2)").arg(group, groups().join(", ")));
            return {};
        }
        blocked += strings(m_groups.value(group).toObject().value("hosts"));
    }
    blocked += settings.extraBlock;
    blocked.removeDuplicates();
    blocked.sort();

    QJsonObject policy = m_policy;
    QStringList extensionIds;
    for (const auto &path : m_allowedUnpacked) extensionIds << unpackedExtensionId(path);
    if (!extensionIds.isEmpty()) policy.insert("ExtensionInstallAllowlist", QJsonArray::fromStringList(extensionIds));

    if (settings.mode == "allowlist") {
        // Everything is blocked except the allowlist. Chromium picks the most
        // specific matching entry and lets the allowlist win a tie, so a site
        // the parent allows by name opens even if a group also blocks it.
        QStringList allowed = m_starter + settings.allow;
        allowed.removeDuplicates();
        allowed.sort();
        policy.insert("URLBlocklist", QJsonArray::fromStringList(QStringList{"*"} + blocked));
        policy.insert("URLAllowlist", QJsonArray::fromStringList(allowed));
    } else {
        policy.insert("URLBlocklist", QJsonArray::fromStringList(blocked));
    }
    return policy;
}

QList<Site> BrowserPolicy::sitesFor(const BrowserSettings &settings) const {
    QList<Site> sites;
    QStringList seen;
    for (const auto &host : m_starter + settings.allow) {
        if (seen.contains(host) || !BrowserSettings::validHost(host)) continue;
        seen << host;
        const auto info = m_siteInfo.value(host).toObject();
        sites << Site{host, info.value("name").toString(host), info.value("emoji").toString(QStringLiteral("🌐"))};
    }
    return sites;
}
