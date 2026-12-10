// SPDX-FileCopyrightText: 2022-2026 UnionTech Software Technology Co., Ltd.
//
// SPDX-License-Identifier: GPL-3.0-or-later

#include "helpermanager.h"
#include "base/command.h"
#include "base/utils.h"
#include "base/consts.h"
#include "base/ddlog.h"
#include "controller/filewatcher.h"
#include "controller/search_db.h"
#include "view/jscontext.h"

#include <QDBusMessage>
#include <QtDBus>
#include <QDBusConnection>
#include <QFileInfo>

namespace {

bool parseAppLangFromMdPath(const QString &path, QString &appName, QString &lang)
{
    if (path.contains("video-guide")) {
        return false;
    }

    const QStringList list = path.split("/");
    if (list.count() < 4) {
        return false;
    }

    if (systemType.contains(list.at(list.count() - 4))) {
        lang = list.at(list.count() - 2);
        appName = list.at(list.count() - 3);
        return true;
    }

    if (list.contains("application") || list.contains("system")) {
        lang = list.at(list.count() - 2);
        appName = list.at(list.count() - 4);
        return true;
    }

    return false;
}

} // namespace

helperManager::helperManager(QObject *parent)
    : QObject(parent)
    , watcherObj(new fileWatcher(this))
    , dbObj(new SearchDb(this))
    , timerObj(new QTimer(this))
    , jsObj(new JsContext(this))
{
    qCDebug(app) << "Initializing helperManager";
    timerObj->setSingleShot(true);
    timerObj->setInterval(1000);

    qCDebug(app) << "Initializing web components";
    initWeb();

    qCDebug(app) << "Initializing database configuration";
    initDbConfig();

    qCDebug(app) << "Setting up signal connections";
    initConnect();
    qCDebug(app) << "helperManager initialized successfully";
}

helperManager::~helperManager()
{
    if (m_webView) {
        qCDebug(app) << "Deleting WpeWebView";
        delete m_webView;
        m_webView = nullptr;
    }
}

/**
 * @brief helperManager::initWeb 初始化web配置
 */
void helperManager::initWeb()
{
    qCDebug(app) << "initWeb";

    m_webView = new WpeWebView;
    m_webView->setFixedSize(400, 200);
    // WPE 场景图依赖窗口真实渲染提交 buffer（隐藏窗口/屏幕外窗口无 expose，
    // renderer 永不就绪，loadFinished 无法回调），故必须 show；但这是后台解析
    // 进程，窗口不能出现在用户面前：Tool 窗口（不进任务栏）+ 全透明 + 不接收
    // 鼠标事件 + 显示不激活。
    m_webView->setWindowFlags(Qt::Tool | Qt::FramelessWindowHint);
    m_webView->setAttribute(Qt::WA_TransparentForMouseEvents);
    m_webView->setAttribute(Qt::WA_ShowWithoutActivating);
    m_webView->setWindowOpacity(0.0);
    m_webView->show();
    connect(m_webView, &WpeWebView::loadFinished, this, &helperManager::webLoadFinish);
    m_webChannel = new QWebChannel(this);
    m_webChannel->registerObject("context", jsObj);
    m_webView->page()->setWebChannel(m_webChannel);
    const QFileInfo info(kSearchIndexPage);
    qCDebug(app) << "Loading web page from:" << info.absoluteFilePath();
    m_webView->load(QUrl::fromLocalFile(info.absoluteFilePath()));
    qCDebug(app) << "Web components initialized";
}

/**
 * @brief helperManager::initDbConfig 初始化数据库配置
 */
void helperManager::initDbConfig()
{
    qCDebug(app) << "initDbConfig";
    dbObj->initDb();
    dbObj->initSearchTable();
    dbObj->initTimeTable();
    qCDebug(app) << "Database initialized";
}

/**
 * @brief helperManager::getModuleInfo 白名单对比
 */
void helperManager::getModuleInfo()
{
    qCDebug(app) << "getModuleInfo";
    //获取数据库中所有文件更新时间
    QMap<QString, QString> mapFile =  dbObj->selectAllFileTime();
    QMap<QString, QString> mapNow;
    QStringList  assetsPathList = Utils::getSystemManualDir();
    qCDebug(app) << "assetsPathList:" << assetsPathList;
    foreach (auto assetsPath, assetsPathList) {
        for (const QString &type : QDir(assetsPath).entryList(QDir::NoDotAndDotDot | QDir::Dirs)) {
            if (type == "system" || type == "application") {
                QString typePath = assetsPath + "/" + type;
                qCDebug(app) << "typePath:" << typePath;
                //监控资源文件夹
                for (QString &module : QDir(typePath).entryList(QDir::NoDotAndDotDot | QDir::Dirs)) {
                    //./manual-assets/application(system)/appName
                    QString modulePath = typePath + "/" + module;
                    qCDebug(app) << "modulePath:" << modulePath;
                    QStringList listAppNameT = QDir(modulePath).entryList(QDir::NoDotAndDotDot | QDir::Dirs);
                    qCDebug(app) << "listAppNameT:" << listAppNameT;

                    if (listAppNameT.count() != 1) {
                        qCCritical(app) << modulePath  << "：there are more folders..:" << listAppNameT.count();
                        continue;
                    }
                    //./manual-assets/application(system)/appName/appNameT
                    QString appPath = modulePath + "/" + listAppNameT.at(0);
                    for (QString &lang : QDir(appPath).entryList(QDir::NoDotAndDotDot | QDir::Dirs)) {
                        if (0 != lang.compare("common")) {
                            //./manual-assets/application(system)/appName/appNameT/lang
                            QString langPath = appPath + "/" + lang;
                            qCDebug(app) << "langPath:" << langPath;
                            for (QString &mdFile : QDir(langPath).entryList(QDir::Files)) {
                                if (mdFile.endsWith("md")) {
                                    //./manual-assets/application(system)/appName/appNameT/lang/md
                                    QString strMd = langPath + "/" + mdFile;
                                    qCDebug(app) << "strMd:" << strMd;
                                    QFileInfo fileInfo(strMd);
                                    if (fileInfo.exists()) {
                                        QString modifyTime = fileInfo.lastModified().toString("yyyy-MM-dd hh:mm:ss.zzz");
                                        mapNow.insert(strMd, modifyTime);
                                        qCDebug(app) << "File changed:" << strMd << "modifyTime:" << modifyTime;
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }

//旧文案结构兼容  /usr/share/deepin-manual/manual-assets/[professional | server]/appName/lang/index.md
#if 1
        for (const QString &system : QDir(assetsPath).entryList(QDir::NoDotAndDotDot | QDir::Dirs)) {
            if (systemType.contains(system)) {
                QString typePath = assetsPath + "/" + system;
                qCDebug(app) << "typePath:" << typePath;
                for (QString &module : QDir(typePath).entryList(QDir::NoDotAndDotDot | QDir::Dirs)) {
                    QString modulePath = typePath + "/" + module;
                    for (QString &lang : QDir(modulePath).entryList(QDir::NoDotAndDotDot | QDir::Dirs)) {
                        // 除了common目录其它其它都是各语言对应文档目录
                        if (0 != lang.compare("common")) {
                            QString strMd = modulePath + "/" + lang + "/index.md";
                            qCDebug(app) << "strMd:" << strMd;
                            QFileInfo fileInfo(strMd);
                            if (fileInfo.exists()) {
                                QString modifyTime = fileInfo.lastModified().toString("yyyy-MM-dd hh:mm:ss.zzz");
                                mapNow.insert(strMd, modifyTime);
                                qCDebug(app) << "File changed:" << strMd << "modifyTime:" << modifyTime;
                            }
                        }
                    }
                }
            }
        }
#endif
    }

    QFileInfo fileInfo(kVideoConfigPath);
    if (fileInfo.exists()) {
        QString modifyTime = fileInfo.lastModified().toString("yyyy-MM-dd hh:mm:ss.zzz");
        mapNow.insert(kVideoConfigPath, modifyTime);
        qCDebug(app) << "File changed:" << kVideoConfigPath << "modifyTime:" << modifyTime;
    }

    reconcileIncompleteIndex(mapFile, mapNow);

    QStringList deleteList;
    QStringList addList;
    QStringList addTime;
    watcherObj->setFileMap(mapNow);
    //白名单对比，得到差异列表信息
    watcherObj->checkMap(mapFile, mapNow, deleteList, addList, addTime);
    qCDebug(app) << "deleteList:" << deleteList;
    qCDebug(app) << "addList:" << addList;
    qCDebug(app) << "addTime:" << addTime;
    handleDb(deleteList, addList, addTime);
}

void helperManager::reconcileIncompleteIndex(QMap<QString, QString> &mapFile,
                                             const QMap<QString, QString> &mapNow)
{
    QStringList stalePaths;

    for (auto it = mapFile.constBegin(); it != mapFile.constEnd(); ++it) {
        const QString &mdPath = it.key();
        if (!mapNow.contains(mdPath)) {
            continue;
        }

        if (mdPath == kVideoConfigPath) {
            if (dbObj->searchEntryCount("video-guide", "zh_CN") == 0
                    || dbObj->searchEntryCount("video-guide", "en_US") == 0) {
                qCWarning(app) << "Incomplete video-guide index, will rebuild:" << mdPath;
                stalePaths.append(mdPath);
            }
            continue;
        }

        QString appName;
        QString lang;
        if (!parseAppLangFromMdPath(mdPath, appName, lang)) {
            continue;
        }

        if (dbObj->searchEntryCount(appName, lang) == 0) {
            qCWarning(app) << "Incomplete search index, will rebuild:"
                           << mdPath << "app:" << appName << "lang:" << lang;
            stalePaths.append(mdPath);
        }
    }

    if (!stalePaths.isEmpty()) {
        dbObj->deleteFilesTimeEntry(stalePaths);
        for (const QString &path : stalePaths) {
            mapFile.remove(path);
        }
        qCDebug(app) << "Cleared stale filetime entries:" << stalePaths.size();
    }
}

void helperManager::initConnect()
{
    qCDebug(app) << "initConnect";
    connect(jsObj, &JsContext::parseMsg, this, &helperManager::onRecvParseMsg);
    connect(watcherObj, &fileWatcher::filelistChange, this, &helperManager::onFilelistChange);
    connect(timerObj, &QTimer::timeout, this, &helperManager::onTimerOut);
    qCDebug(app) << "Signal connections established";
}

/**
 * @brief helperManager::handleDb
 * @param deleteList   比较得出删除的文件
 * @param addList      比较得出新增的文件（文件增加 & 文件被修改）
 * @param addTime      新增文件更新时间
 * @note  mdPath: ./manual-assets/system(application)/appName[应用名称]/appNameT[应用项目名称]/lang/xxx.md
 */
void helperManager::handleDb(const QStringList &deleteList, const QStringList &addList, const QStringList &addTime)
{
    qCDebug(app) << deleteList.count() << " " << addList.count();
    if (!deleteList.isEmpty()) {
        qCDebug(app) << "deleteList:" << deleteList;
        dbObj->deleteFilesTimeEntry(deleteList);
        QStringList appList;
        QStringList langList;
        for (const QString &path : deleteList) {
            if (path.contains("video-guide")) {
                appList << "video-guide" << "video-guide";
                langList << "en_US" << "zh_CN";
                qCDebug(app) << "video-guide file changed, delete all entries";
            } else {
                QStringList list = path.split("/");
                if (list.count() >= 4) {
                    langList.append(list.at(list.count() - 2));
                    appList.append(list.at(list.count() - 4));
                    qCDebug(app) << "langList:" << langList << "appList:" << appList;
                }
                qCDebug(app) << "deleteList:" << path;
            }
        }

        dbObj->deleteSearchInfo(appList, langList);
    }

    qCDebug(app) << addList.count() << " " << addTime.count();
    QStringList tmpAddList = addList;
    int videoIndex = tmpAddList.indexOf(kVideoConfigPath);
    if (videoIndex >= 0) { //视频配置文件单独拿出来处理
//        tmpAddList.removeAt(videoIndex);
        QFile file(kVideoConfigPath);
        if (!file.open(QIODevice::ReadOnly)) {
            qCDebug(app) << "Failed to open video config file.";
        } else {
            QByteArray jsonData = file.readAll();
            QJsonDocument jsonDoc = QJsonDocument::fromJson(jsonData);
            if (jsonDoc.isNull()) {
                qCDebug(app) << "Failed to parse JSON of video config file.";
            } else {
                QJsonObject jsonObj = jsonDoc.object();

                QMap<QString, QStringList> anchors;
                QStringList anchorIdList;
                QMap<QString, QStringList> anchorInitialList;
                QMap<QString, QStringList> anchorSpellList;
                QStringList contents;

                for (QString key : jsonObj.keys()) {
                    QJsonValue jsValue = jsonObj.value(key);
                    if (jsValue.isArray() && key == "videos") {
                        QJsonArray jsArray = jsValue.toArray();
                        QJsonArray resultArray;
                        for (int i = 0; i < jsArray.count(); i++) {
                            if (jsArray[i].isObject()) {
                                QJsonObject obj = jsArray[i].toObject();
                                if (obj["name[en_US]"].isString() && obj["name[zh_CN]"].isString()) {
                                    anchors["en_US"].append(obj["name[en_US]"].toString());
                                    anchors["zh_CN"].append(obj["name[zh_CN]"].toString());
                                    anchors["zh_HK"].append(obj["name[zh_HK]"].toString());
                                    anchors["zh_TW"].append(obj["name[zh_TW]"].toString());

                                    anchorInitialList["en_US"].append("");
                                    anchorInitialList["zh_CN"].append("");
                                    anchorInitialList["zh_HK"].append("");
                                    anchorInitialList["zh_TW"].append("");

#if (QT_VERSION < QT_VERSION_CHECK(6, 0, 0))
                                    QRegExp regExp("[1-9]");
#else
                                    QRegularExpression regExp("[1-9]");
#endif

                                    anchorSpellList["en_US"].append(obj["name[en_US]"].toString().remove(" "));
                                    anchorSpellList["zh_CN"].append(Dtk::Core::Chinese2Pinyin(obj["name[zh_CN]"].toString()).remove(regExp));
                                    anchorSpellList["zh_HK"].append("");
                                    anchorSpellList["zh_TW"].append("");

                                    anchorIdList.append(QString("h%0").arg(i));
                                    contents.append(obj["url"].toString());
                                    qCDebug(app) << "video name:" << obj["name[en_US]"].toString() << obj["name[zh_CN]"].toString();
                                }
                            }
                        }
                    }
                    for(QString lang_key : anchors.keys()) {
                        if (anchorInitialList.keys().contains(lang_key) && anchorSpellList.keys().contains(lang_key)) {
                            dbObj->addSearchEntry("video-guide", lang_key, anchors[lang_key], anchorInitialList[lang_key], anchorSpellList[lang_key], anchorIdList, contents);
                            qCDebug(app) << "video-guide addSearchEntry:" << anchors[lang_key] << anchorInitialList[lang_key] << anchorSpellList[lang_key] << anchorIdList << contents;
                        }
                    }
                }
            }
        }
        QFileInfo videoFileInfo(kVideoConfigPath);
        if (videoFileInfo.exists()) {
            dbObj->insertFileTimeEntry(kVideoConfigPath,
                                       videoFileInfo.lastModified().toString("yyyy-MM-dd hh:mm:ss.zzz"));
        }
    }

    QStringList list = handlePriority(tmpAddList);
    qCDebug(app) << "addList:" << list;

    if (!list.isEmpty()) {
        // filetime 在 onRecvParseMsg 写入 search 成功之后；此处仅触发 md 解析
        if (jsObj && m_webView) {
            QString strChange = list.join(",");
            qCDebug(app) << strChange;

            m_webView->page()->runJavaScript(QString("parseMdList('%1')").arg(strChange));
        }
    }

    deleteTList = deleteList;
    addTList = list;
    timerObj->start();
    qCDebug(app) << "handleDb end";
}

/**
 * @brief helperManager::dbusSend dbus通知刷新
 * @param deleteList 删除的文件列表
 * @param addList    更新的文件列表
 */
void helperManager::dbusSend(const QStringList &deleteList, const QStringList &addList)
{
    QStringList list;
    list << deleteList;
    list << addList;

    qCDebug(app) << list;
    if (!list.isEmpty()) {
        QDBusMessage msg =
            QDBusMessage::createMethodCall("com.deepin.Manual.FilesUpdate",
                                           "/com/deepin/Manual/FilesUpdate",
                                           "local.ManualFilesUpdateProxy",
                                           "OnFilesUpdate");
        msg << list;
        QDBusMessage response = QDBusConnection::sessionBus().call(msg);

        if (response.type() == QDBusMessage::ReplyMessage) {
            qCDebug(app) << "ReplyMessage";
        } else if (response.type() == QDBusMessage::ErrorMessage) {
            qCDebug(app) << "ErrorMessage: " << QDBusConnection::sessionBus().lastError().message();
        }
    }
    qCDebug(app) << "dbusSend end";
}

/**
 * @brief helperManager::handlePriority
 * @param list  修改的md文件列表
 * @return  返回列表，同类型优先级最高的一个。
 * @note 先获取当前系统类型优先字段排序， 然后再判断对应的优先文件是否存，返回优先列表
 */
QStringList helperManager::handlePriority(const QStringList &list)
{
    qCDebug(app) << list;
    QStringList omitType = Utils::systemToOmitCompat(Utils::uosEditionType());
    qCDebug(app) << omitType;
    QStringList moduleList;
    QStringList retList;
    //key: md路径  value:md文件是否为最高优先级别
    QMap<QString, bool> map;

    for (int i = 0; i < list.count(); i++) {
        QString mdPath = list.at(i);
        QStringList splitList = mdPath.split("/");

        //新文案结构 /usr/share/deepin-manual/manual-assets/[application | system]/appName/appNameT/land/*_appNameT.md
        if (splitList.contains("application") || splitList.contains("system")) {
            // 段数不足时无法解析出模块名与语言，跳过防止 at() 负索引越界崩溃
            if (splitList.count() < 4) {
                qCWarning(app) << "invalid manual md path, ignore:" << mdPath;
                continue;
            }
            QString moduleLang = splitList.at(splitList.count() - 4) + splitList.at(splitList.count() - 2);
            QString mdFile = splitList.at(splitList.count() - 1);
            QStringList listTemp = mdFile.split("_");
            qCDebug(app) << "moduleLang:" << moduleLang << "mdFile:" << mdFile << "listTemp:" << listTemp;
            // 首位如果包含在系统类型里， 则代表其为特定系统类型文件*_appName.md，否则为默认文件appName.md
            if (!systemList.contains(listTemp.at(0))) {
                qCDebug(app) << "omitType:" << omitType << "listTemp:" << listTemp;
                //如果之前没有对应的模块语言的md文件， 则直接添加
                if (!moduleList.contains(moduleLang)) {
                    moduleList.append(moduleLang);
                    retList.append(mdPath);
                    qCDebug(app) << "add moduleLang:" << moduleLang;
                }
                //如果之前存在对应的模块语言的md文件，则判断对应文件是否为最高优先级， 不是最高优先级，则添加。
                else if (!map.value(moduleLang)) {
                    qCDebug(app) << "moduleLang:" << moduleLang << "mdFile:" << mdFile << "listTemp:" << listTemp;
                    int nIndex = moduleList.indexOf(moduleLang);
                    if (nIndex != -1) {
                        moduleList.removeAt(nIndex);
                        retList.removeAt(nIndex);
                        qCDebug(app) << "remove moduleLang:" << moduleLang;
                    }
                    moduleList.append(moduleLang);
                    map.insert(moduleLang, false);
                    retList.append(mdPath);
                    qCDebug(app) << "add moduleLang:" << moduleLang;
                }
            } else if (systemList.contains(listTemp.at(0)) && omitType.contains(listTemp.at(0))) {
                int nIndex = moduleList.indexOf(moduleLang);
                qCDebug(app) << "nIndex:" << nIndex;
                if (nIndex != -1) {
                    moduleList.removeAt(nIndex);
                    retList.removeAt(nIndex);
                    qCDebug(app) << "remove moduleLang:" << moduleLang;
                }
                moduleList.append(moduleLang);
                map.insert(moduleLang, true);
                retList.append(mdPath);
                qCDebug(app) << "add moduleLang:" << moduleLang;
            }
        }

//旧文案结构兼容  /usr/share/deepin-manual/manual-assets/[professional | server]/appName/lang/index.md
#if 1
        if (splitList.count() == 9 && systemType.contains(splitList.at(5))) {
            qCDebug(app) << "old structure";
            QString moduleLang = splitList.at(splitList.count() - 3) + splitList.at(splitList.count() - 2);
            if (!moduleList.contains(moduleLang)) {
                moduleList.append(moduleLang);
                map.insert(moduleLang, false);
                retList.append(mdPath);
                qCDebug(app) << "add moduleLang:" << moduleLang;
            }
        }
#endif
    }
    qCDebug(app) << "moduleList:" << moduleList << "retList:" << retList;
    return  retList;
}

void helperManager::onFilelistChange(QStringList deleteList, QStringList addList, QStringList addTime)
{
    qCDebug(app) << "onFilelistChange";
    handleDb(deleteList, addList, addTime);
    qCDebug(app) << "onFilelistChange end";
}

void helperManager::webLoadFinish(bool ok)
{
    qCDebug(app) << "dmanHelper load web======>" << ok;
    getModuleInfo();
    qCDebug(app) << "dmanHelper load web end";
}

/**
 * @brief helperManager::onRecvParseMsg  md文件内容处理， 插入数据库
 * @param msg  解析md返回的内容
 * @param path 解析md文件的路径  ./manual-assets/application(system)/appName/appNameT/lang/md
 */
void helperManager::onRecvParseMsg(const QString &msg, const QString &path)
{
    qCDebug(app) << "onRecvParseMsg";
    QStringList pathList = path.split("/");
    // 段数不足时无法解析出语言和应用名，直接忽略，防止 at() 负索引越界崩溃
    if (pathList.count() < 4) {
        qCWarning(app) << "invalid manual md path, ignore:" << path;
        return;
    }
    QString lang = pathList.at(pathList.count() - 2);
    QString appName = pathList.at(pathList.count() - 4);

//旧文案结构兼容  /usr/share/deepin-manual/manual-assets/[professional | server]/appName/lang/index.md
#if 1
    if (systemType.contains(pathList.at(pathList.count() - 4))) {
        lang = pathList.at(pathList.count() - 2);
        appName = pathList.at(pathList.count() - 3);
        qCDebug(app) << "old structure";
    }
#endif

    qCDebug(app) << "msg:" << msg << "path:" << path << "lang:" << lang << "appName:" << appName;
    QJsonDocument document = QJsonDocument::fromJson(msg.toLocal8Bit());
    const QJsonArray array = document.array();
    QStringList anchors;
    QStringList anchorIdList;
    QStringList anchorInitialList;
    QStringList anchorSpellList;
    QStringList contents;
    bool invalid_entry = false;
    for (const QJsonValue &value : array) {
        if (!value.isArray()) {
            qCWarning(app) << "Invalid JSON entry in MD parse result";
            invalid_entry = true;
            break;
        }

        const QJsonArray anchor = value.toArray();
        const QString id = anchor.at(0).toString();
        anchorIdList.append(id);
        const QString title_ch = anchor.at(1).toString();
        QString title_us = anchor.at(1).toString();
        anchors.append(title_ch);
        if (lang == "zh_CN") {
            qCDebug(app) << "title_ch:" << title_ch;
#if (QT_VERSION < QT_VERSION_CHECK(6, 0, 0))
            QRegExp regExp("[1-9]");
#else
            QRegularExpression regExp("[1-9]");
#endif
            QString str = Dtk::Core::Chinese2Pinyin(title_ch).remove(regExp);
            anchorSpellList.append(str);
            if (id == "h0") {
                qCDebug(app) << "id is h0";
                QString anchorInitial;
                for (int i = 0; i < title_ch.length(); i++) {
                    anchorInitial.append(Dtk::Core::Chinese2Pinyin(title_ch.at(i)).left(1));
                }
                anchorInitialList.append(anchorInitial);
            } else {
                anchorInitialList.append("");
            }
        } else if (lang == "en_US") {
            qCDebug(app) << "title_us:" << title_us;
            if (id == "h0") {
                qCDebug(app) << "id is h0";
                QStringList listTitle = title_us.split(" ");
                QString anchorInitial;
                for (QString str : listTitle) {
                    anchorInitial.append(str.left(1));
                }
                anchorInitialList.append(anchorInitial);
            } else {
                anchorInitialList.append("");
                qCDebug(app) << "anchorInitialList:" << anchorInitialList;
            }
            anchorSpellList.append(title_us.remove(" "));
        } else {
            anchorInitialList.append("");
            anchorSpellList.append("");
            qCDebug(app) << "anchorInitialList:" << anchorInitialList << "anchorSpellList:" << anchorSpellList;
        }
        const QString content = anchor.at(2).toString();
        contents.append(content);
    }

    qCDebug(app) << "anchors:" << anchors << "anchorIdList:" << anchorIdList << "anchorInitialList:" << anchorInitialList << "anchorSpellList:" << anchorSpellList << "contents:" << contents;
    if (!invalid_entry) {
        dbObj->addSearchEntry(appName, lang, anchors, anchorInitialList, anchorSpellList, anchorIdList, contents, path);
        qCDebug(app) << "addSearchEntry end";

        QFileInfo fileInfo(path);
        if (fileInfo.exists()) {
            dbObj->insertFileTimeEntry(path,
                                       fileInfo.lastModified().toString("yyyy-MM-dd hh:mm:ss.zzz"));
            qCDebug(app) << "insertFileTimeEntry after addSearchEntry:" << path;
        }
    }
    //获取内容解析返回 重置定时器
    timerObj->start();
    qCDebug(app) << "onRecvParseMsg end";
}

/**
 * @brief helperManager::onTimerOut 定时器 通知前端刷新
 */
void helperManager::onTimerOut()
{
    qCDebug(app) << "onTimerOut";
    if (!deleteTList.isEmpty() || !addTList.isEmpty()) {
        dbusSend(deleteTList, addTList);
        qCDebug(app) << "dbusSend end";
    }
    qCDebug(app) << "onTimerOut end";
}
