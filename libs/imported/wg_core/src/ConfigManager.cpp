#include "ConfigManager.h"
#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QStandardPaths>  // GW-ADAPT
#include <QCoreApplication>  // GW-ADAPT

ConfigManager::ConfigManager(QString configPath) : m_configPath(std::move(configPath)) {}

// GW-ADAPT: default location for the Workbench (see ConfigManager.h).
ConfigManager::ConfigManager() : m_configPath(defaultConfigPath()) {}

QString ConfigManager::defaultConfigPath() {
    const QString overridePath = qEnvironmentVariable("GW_GSLIB_TOOLBOX_CONFIG");
    if (!overridePath.isEmpty())
        return overridePath;
    return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation)
           + QStringLiteral("/GeostatWorkbench/gslib-toolbox.json");
}

QString ConfigManager::bundledGslibPath() {
    return QCoreApplication::applicationDirPath() + QStringLiteral("/gslib");
}

QString ConfigManager::resolvedGslibPath(const AppConfig &config) {
    return config.gslibPath.isEmpty() ? bundledGslibPath() : config.gslibPath;
}

AppConfig ConfigManager::load() const {
    AppConfig config;
    QFile file(m_configPath);
    if (!file.open(QIODevice::ReadOnly))
        return config;

    QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
    if (!doc.isObject())
        return config;
    QJsonObject obj = doc.object();

    config.gslibPath = obj.value("gslibPath").toString();
    config.defaultParFile = obj.value("defaultParFile").toString();
    config.externalEditor = obj.value("externalEditor").toString();
    config.saveParFile = obj.value("saveParFile").toBool(true);
    config.warnIfExecutableMissing = obj.value("warnIfExecutableMissing").toBool(true);
    config.showComments = obj.value("showComments").toBool(true);
    for (const QJsonValue &v : obj.value("recentWorkingDirectories").toArray())
        config.recentWorkingDirectories << v.toString();

    return config;
}

bool ConfigManager::save(const AppConfig &config, QString *errorOut) const {
    QJsonObject obj;
    obj["gslibPath"] = config.gslibPath;
    obj["defaultParFile"] = config.defaultParFile;
    obj["externalEditor"] = config.externalEditor;
    obj["saveParFile"] = config.saveParFile;
    obj["warnIfExecutableMissing"] = config.warnIfExecutableMissing;
    obj["showComments"] = config.showComments;
    obj["recentWorkingDirectories"] = QJsonArray::fromStringList(config.recentWorkingDirectories);

    QDir().mkpath(QFileInfo(m_configPath).absolutePath());
    QFile file(m_configPath);
    if (!file.open(QIODevice::WriteOnly)) {
        if (errorOut) *errorOut = "Cannot open for write: " + m_configPath;
        return false;
    }
    QByteArray json = QJsonDocument(obj).toJson();
    qint64 written = file.write(json);
    if (written != json.size()) {
        if (errorOut) *errorOut = "Write failed or incomplete: wrote " + QString::number(written) +
                                   " of " + QString::number(json.size()) + " bytes to " + m_configPath;
        return false;
    }
    return true;
}
