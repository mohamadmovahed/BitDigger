// SPDX-License-Identifier: GPL-3.0-or-later
#include "gui/ToolRegistry.h"

#include "tools/BuiltinTools.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QLibrary>

#include <algorithm>

namespace bd {

ToolRegistry::ToolRegistry() {
    registerBuiltinTools(*this);
}

ToolRegistry::~ToolRegistry() {
    m_tools.clear(); // destroy plugin tools while their libraries are still loaded
}

void ToolRegistry::add(std::unique_ptr<ITool> tool) {
    if (!tool) {
        return;
    }
    const std::string id = tool->info().id;
    if (find(id)) {
        m_messages << QObject::tr("%1: tool \"%2\" ignored, the id is already used")
                          .arg(m_currentPlugin, QString::fromStdString(id));
        return;
    }
    m_tools.push_back(std::move(tool));
}

const ITool* ToolRegistry::find(const std::string& id) const {
    for (const auto& t : m_tools) {
        if (t->info().id == id) {
            return t.get();
        }
    }
    return nullptr;
}

void ToolRegistry::remove(const std::string& id) {
    m_tools.erase(std::remove_if(m_tools.begin(), m_tools.end(), [&](const auto& t) { return t->info().id == id; }),
                  m_tools.end());
}

QStringList ToolRegistry::defaultPluginFolders() {
    const QString appDir = QCoreApplication::applicationDirPath();
    QStringList folders{appDir + "/plugins", appDir + "/../lib/bitdigger/plugins"};
    const QString env = qEnvironmentVariable("BITDIGGER_PLUGIN_PATH");
    if (!env.isEmpty()) {
        folders += env.split(QDir::listSeparator(), Qt::SkipEmptyParts);
    }
    return folders;
}

QStringList ToolRegistry::loadPlugins(const QStringList& folders) {
    QStringList messages;
    using VersionFn = int (*)();
    using RegisterFn = void (*)(ToolSink&);
    for (const QString& folder : folders) {
        const QDir dir(folder);
        if (!dir.exists()) {
            continue;
        }
        for (const QFileInfo& file : dir.entryInfoList(QDir::Files, QDir::Name)) {
            if (!QLibrary::isLibrary(file.fileName())) {
                continue;
            }
            auto lib = std::make_unique<QLibrary>(file.absoluteFilePath());
            const QString name = file.fileName();
            if (!lib->load()) {
                messages << QObject::tr("%1: cannot load (%2)").arg(name, lib->errorString());
                continue;
            }
            auto version = reinterpret_cast<VersionFn>(lib->resolve("bitdigger_plugin_api_version"));
            auto registerTools = reinterpret_cast<RegisterFn>(lib->resolve("bitdigger_register_tools"));
            if (!version || !registerTools) {
                messages << QObject::tr("%1: not a BitDigger plugin").arg(name);
                lib->unload();
                continue;
            }
            if (version() != kPluginApiVersion) {
                messages << QObject::tr("%1: built for plugin API %2, this BitDigger needs %3")
                                .arg(name)
                                .arg(version())
                                .arg(kPluginApiVersion);
                lib->unload();
                continue;
            }
            const std::size_t before = m_tools.size();
            m_currentPlugin = name;
            registerTools(*this);
            messages << QObject::tr("%1: %n tool(s) loaded", nullptr, static_cast<int>(m_tools.size() - before)).arg(name);
            m_libraries.push_back(std::move(lib));
        }
    }
    m_messages << messages;
    return messages;
}

} // namespace bd
