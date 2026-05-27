/****************************************************************************
** Meta object code from reading C++ file 'AgentTabWidget.h'
**
** Created by: The Qt Meta Object Compiler version 68 (Qt 6.2.4)
**
** WARNING! All changes made in this file will be lost!
*****************************************************************************/

#include <memory>
#include "../../../gui/AgentTabWidget.h"
#include <QtNetwork/QSslError>
#include <QtGui/qtextcursor.h>
#include <QtCore/qbytearray.h>
#include <QtCore/qmetatype.h>
#if !defined(Q_MOC_OUTPUT_REVISION)
#error "The header file 'AgentTabWidget.h' doesn't include <QObject>."
#elif Q_MOC_OUTPUT_REVISION != 68
#error "This file was generated using the moc from 6.2.4. It"
#error "cannot be used with the include files from this version of Qt."
#error "(The moc has changed too much.)"
#endif

QT_BEGIN_MOC_NAMESPACE
QT_WARNING_PUSH
QT_WARNING_DISABLE_DEPRECATED
struct qt_meta_stringdata_PulsingApprovalPanel_t {
    const uint offsetsAndSize[4];
    char stringdata0[33];
};
#define QT_MOC_LITERAL(ofs, len) \
    uint(offsetof(qt_meta_stringdata_PulsingApprovalPanel_t, stringdata0) + ofs), len 
static const qt_meta_stringdata_PulsingApprovalPanel_t qt_meta_stringdata_PulsingApprovalPanel = {
    {
QT_MOC_LITERAL(0, 20), // "PulsingApprovalPanel"
QT_MOC_LITERAL(21, 11) // "borderColor"

    },
    "PulsingApprovalPanel\0borderColor"
};
#undef QT_MOC_LITERAL

static const uint qt_meta_data_PulsingApprovalPanel[] = {

 // content:
      10,       // revision
       0,       // classname
       0,    0, // classinfo
       0,    0, // methods
       1,   14, // properties
       0,    0, // enums/sets
       0,    0, // constructors
       0,       // flags
       0,       // signalCount

 // properties: name, type, flags
       1, QMetaType::QColor, 0x00015103, uint(-1), 0,

       0        // eod
};

void PulsingApprovalPanel::qt_static_metacall(QObject *_o, QMetaObject::Call _c, int _id, void **_a)
{

#ifndef QT_NO_PROPERTIES
    if (_c == QMetaObject::ReadProperty) {
        auto *_t = static_cast<PulsingApprovalPanel *>(_o);
        (void)_t;
        void *_v = _a[0];
        switch (_id) {
        case 0: *reinterpret_cast< QColor*>(_v) = _t->borderColor(); break;
        default: break;
        }
    } else if (_c == QMetaObject::WriteProperty) {
        auto *_t = static_cast<PulsingApprovalPanel *>(_o);
        (void)_t;
        void *_v = _a[0];
        switch (_id) {
        case 0: _t->setBorderColor(*reinterpret_cast< QColor*>(_v)); break;
        default: break;
        }
    } else if (_c == QMetaObject::ResetProperty) {
    } else if (_c == QMetaObject::BindableProperty) {
    }
#endif // QT_NO_PROPERTIES
    (void)_o;
    (void)_id;
    (void)_c;
    (void)_a;
}

const QMetaObject PulsingApprovalPanel::staticMetaObject = { {
    QMetaObject::SuperData::link<QFrame::staticMetaObject>(),
    qt_meta_stringdata_PulsingApprovalPanel.offsetsAndSize,
    qt_meta_data_PulsingApprovalPanel,
    qt_static_metacall,
    nullptr,
qt_incomplete_metaTypeArray<qt_meta_stringdata_PulsingApprovalPanel_t
, QtPrivate::TypeAndForceComplete<QColor, std::true_type>, QtPrivate::TypeAndForceComplete<PulsingApprovalPanel, std::true_type>



>,
    nullptr
} };


const QMetaObject *PulsingApprovalPanel::metaObject() const
{
    return QObject::d_ptr->metaObject ? QObject::d_ptr->dynamicMetaObject() : &staticMetaObject;
}

void *PulsingApprovalPanel::qt_metacast(const char *_clname)
{
    if (!_clname) return nullptr;
    if (!strcmp(_clname, qt_meta_stringdata_PulsingApprovalPanel.stringdata0))
        return static_cast<void*>(this);
    return QFrame::qt_metacast(_clname);
}

int PulsingApprovalPanel::qt_metacall(QMetaObject::Call _c, int _id, void **_a)
{
    _id = QFrame::qt_metacall(_c, _id, _a);
    if (_id < 0)
        return _id;
    
#ifndef QT_NO_PROPERTIES
    if (_c == QMetaObject::ReadProperty || _c == QMetaObject::WriteProperty
            || _c == QMetaObject::ResetProperty || _c == QMetaObject::BindableProperty
            || _c == QMetaObject::RegisterPropertyMetaType) {
        qt_static_metacall(this, _c, _id, _a);
        _id -= 1;
    }
#endif // QT_NO_PROPERTIES
    return _id;
}
struct qt_meta_stringdata_AgentToastBar_t {
    const uint offsetsAndSize[2];
    char stringdata0[14];
};
#define QT_MOC_LITERAL(ofs, len) \
    uint(offsetof(qt_meta_stringdata_AgentToastBar_t, stringdata0) + ofs), len 
static const qt_meta_stringdata_AgentToastBar_t qt_meta_stringdata_AgentToastBar = {
    {
QT_MOC_LITERAL(0, 13) // "AgentToastBar"

    },
    "AgentToastBar"
};
#undef QT_MOC_LITERAL

static const uint qt_meta_data_AgentToastBar[] = {

 // content:
      10,       // revision
       0,       // classname
       0,    0, // classinfo
       0,    0, // methods
       0,    0, // properties
       0,    0, // enums/sets
       0,    0, // constructors
       0,       // flags
       0,       // signalCount

       0        // eod
};

void AgentToastBar::qt_static_metacall(QObject *_o, QMetaObject::Call _c, int _id, void **_a)
{
    (void)_o;
    (void)_id;
    (void)_c;
    (void)_a;
}

const QMetaObject AgentToastBar::staticMetaObject = { {
    QMetaObject::SuperData::link<QFrame::staticMetaObject>(),
    qt_meta_stringdata_AgentToastBar.offsetsAndSize,
    qt_meta_data_AgentToastBar,
    qt_static_metacall,
    nullptr,
qt_incomplete_metaTypeArray<qt_meta_stringdata_AgentToastBar_t
, QtPrivate::TypeAndForceComplete<AgentToastBar, std::true_type>



>,
    nullptr
} };


const QMetaObject *AgentToastBar::metaObject() const
{
    return QObject::d_ptr->metaObject ? QObject::d_ptr->dynamicMetaObject() : &staticMetaObject;
}

void *AgentToastBar::qt_metacast(const char *_clname)
{
    if (!_clname) return nullptr;
    if (!strcmp(_clname, qt_meta_stringdata_AgentToastBar.stringdata0))
        return static_cast<void*>(this);
    return QFrame::qt_metacast(_clname);
}

int AgentToastBar::qt_metacall(QMetaObject::Call _c, int _id, void **_a)
{
    _id = QFrame::qt_metacall(_c, _id, _a);
    return _id;
}
struct qt_meta_stringdata_AgentTabWidget_t {
    const uint offsetsAndSize[40];
    char stringdata0[288];
};
#define QT_MOC_LITERAL(ofs, len) \
    uint(offsetof(qt_meta_stringdata_AgentTabWidget_t, stringdata0) + ofs), len 
static const qt_meta_stringdata_AgentTabWidget_t qt_meta_stringdata_AgentTabWidget = {
    {
QT_MOC_LITERAL(0, 14), // "AgentTabWidget"
QT_MOC_LITERAL(15, 17), // "downloadRequested"
QT_MOC_LITERAL(33, 0), // ""
QT_MOC_LITERAL(34, 31), // "DownloadManager::DownloadRecord"
QT_MOC_LITERAL(66, 6), // "record"
QT_MOC_LITERAL(73, 15), // "renameRequested"
QT_MOC_LITERAL(89, 7), // "agentId"
QT_MOC_LITERAL(97, 7), // "newName"
QT_MOC_LITERAL(105, 16), // "approveRequested"
QT_MOC_LITERAL(122, 13), // "denyRequested"
QT_MOC_LITERAL(136, 15), // "deleteRequested"
QT_MOC_LITERAL(152, 28), // "installerRedownloadRequested"
QT_MOC_LITERAL(181, 14), // "updateFromJson"
QT_MOC_LITERAL(196, 8), // "agentObj"
QT_MOC_LITERAL(205, 16), // "setInstallerPath"
QT_MOC_LITERAL(222, 4), // "path"
QT_MOC_LITERAL(227, 21), // "remoteRemovalComplete"
QT_MOC_LITERAL(249, 15), // "agentApiBaseUrl"
QT_MOC_LITERAL(265, 18), // "setAgentApiBaseUrl"
QT_MOC_LITERAL(284, 3) // "url"

    },
    "AgentTabWidget\0downloadRequested\0\0"
    "DownloadManager::DownloadRecord\0record\0"
    "renameRequested\0agentId\0newName\0"
    "approveRequested\0denyRequested\0"
    "deleteRequested\0installerRedownloadRequested\0"
    "updateFromJson\0agentObj\0setInstallerPath\0"
    "path\0remoteRemovalComplete\0agentApiBaseUrl\0"
    "setAgentApiBaseUrl\0url"
};
#undef QT_MOC_LITERAL

static const uint qt_meta_data_AgentTabWidget[] = {

 // content:
      10,       // revision
       0,       // classname
       0,    0, // classinfo
      11,   14, // methods
       0,    0, // properties
       0,    0, // enums/sets
       0,    0, // constructors
       0,       // flags
       6,       // signalCount

 // signals: name, argc, parameters, tag, flags, initial metatype offsets
       1,    1,   80,    2, 0x06,    1 /* Public */,
       5,    2,   83,    2, 0x06,    3 /* Public */,
       8,    1,   88,    2, 0x06,    6 /* Public */,
       9,    1,   91,    2, 0x06,    8 /* Public */,
      10,    1,   94,    2, 0x06,   10 /* Public */,
      11,    1,   97,    2, 0x06,   12 /* Public */,

 // slots: name, argc, parameters, tag, flags, initial metatype offsets
      12,    1,  100,    2, 0x0a,   14 /* Public */,
      14,    1,  103,    2, 0x0a,   16 /* Public */,
      16,    0,  106,    2, 0x10a,   18 /* Public | MethodIsConst  */,
      17,    0,  107,    2, 0x10a,   19 /* Public | MethodIsConst  */,
      18,    1,  108,    2, 0x0a,   20 /* Public */,

 // signals: parameters
    QMetaType::Void, 0x80000000 | 3,    4,
    QMetaType::Void, QMetaType::QString, QMetaType::QString,    6,    7,
    QMetaType::Void, QMetaType::QString,    6,
    QMetaType::Void, QMetaType::QString,    6,
    QMetaType::Void, QMetaType::QString,    6,
    QMetaType::Void, QMetaType::QString,    6,

 // slots: parameters
    QMetaType::Void, QMetaType::QJsonObject,   13,
    QMetaType::Void, QMetaType::QString,   15,
    QMetaType::Bool,
    QMetaType::QString,
    QMetaType::Void, QMetaType::QString,   19,

       0        // eod
};

void AgentTabWidget::qt_static_metacall(QObject *_o, QMetaObject::Call _c, int _id, void **_a)
{
    if (_c == QMetaObject::InvokeMetaMethod) {
        auto *_t = static_cast<AgentTabWidget *>(_o);
        (void)_t;
        switch (_id) {
        case 0: _t->downloadRequested((*reinterpret_cast< std::add_pointer_t<DownloadManager::DownloadRecord>>(_a[1]))); break;
        case 1: _t->renameRequested((*reinterpret_cast< std::add_pointer_t<QString>>(_a[1])),(*reinterpret_cast< std::add_pointer_t<QString>>(_a[2]))); break;
        case 2: _t->approveRequested((*reinterpret_cast< std::add_pointer_t<QString>>(_a[1]))); break;
        case 3: _t->denyRequested((*reinterpret_cast< std::add_pointer_t<QString>>(_a[1]))); break;
        case 4: _t->deleteRequested((*reinterpret_cast< std::add_pointer_t<QString>>(_a[1]))); break;
        case 5: _t->installerRedownloadRequested((*reinterpret_cast< std::add_pointer_t<QString>>(_a[1]))); break;
        case 6: _t->updateFromJson((*reinterpret_cast< std::add_pointer_t<QJsonObject>>(_a[1]))); break;
        case 7: _t->setInstallerPath((*reinterpret_cast< std::add_pointer_t<QString>>(_a[1]))); break;
        case 8: { bool _r = _t->remoteRemovalComplete();
            if (_a[0]) *reinterpret_cast< bool*>(_a[0]) = std::move(_r); }  break;
        case 9: { QString _r = _t->agentApiBaseUrl();
            if (_a[0]) *reinterpret_cast< QString*>(_a[0]) = std::move(_r); }  break;
        case 10: _t->setAgentApiBaseUrl((*reinterpret_cast< std::add_pointer_t<QString>>(_a[1]))); break;
        default: ;
        }
    } else if (_c == QMetaObject::IndexOfMethod) {
        int *result = reinterpret_cast<int *>(_a[0]);
        {
            using _t = void (AgentTabWidget::*)(const DownloadManager::DownloadRecord & );
            if (*reinterpret_cast<_t *>(_a[1]) == static_cast<_t>(&AgentTabWidget::downloadRequested)) {
                *result = 0;
                return;
            }
        }
        {
            using _t = void (AgentTabWidget::*)(const QString & , const QString & );
            if (*reinterpret_cast<_t *>(_a[1]) == static_cast<_t>(&AgentTabWidget::renameRequested)) {
                *result = 1;
                return;
            }
        }
        {
            using _t = void (AgentTabWidget::*)(const QString & );
            if (*reinterpret_cast<_t *>(_a[1]) == static_cast<_t>(&AgentTabWidget::approveRequested)) {
                *result = 2;
                return;
            }
        }
        {
            using _t = void (AgentTabWidget::*)(const QString & );
            if (*reinterpret_cast<_t *>(_a[1]) == static_cast<_t>(&AgentTabWidget::denyRequested)) {
                *result = 3;
                return;
            }
        }
        {
            using _t = void (AgentTabWidget::*)(const QString & );
            if (*reinterpret_cast<_t *>(_a[1]) == static_cast<_t>(&AgentTabWidget::deleteRequested)) {
                *result = 4;
                return;
            }
        }
        {
            using _t = void (AgentTabWidget::*)(const QString & );
            if (*reinterpret_cast<_t *>(_a[1]) == static_cast<_t>(&AgentTabWidget::installerRedownloadRequested)) {
                *result = 5;
                return;
            }
        }
    }
}

const QMetaObject AgentTabWidget::staticMetaObject = { {
    QMetaObject::SuperData::link<QWidget::staticMetaObject>(),
    qt_meta_stringdata_AgentTabWidget.offsetsAndSize,
    qt_meta_data_AgentTabWidget,
    qt_static_metacall,
    nullptr,
qt_incomplete_metaTypeArray<qt_meta_stringdata_AgentTabWidget_t
, QtPrivate::TypeAndForceComplete<AgentTabWidget, std::true_type>, QtPrivate::TypeAndForceComplete<void, std::false_type>, QtPrivate::TypeAndForceComplete<const DownloadManager::DownloadRecord &, std::false_type>, QtPrivate::TypeAndForceComplete<void, std::false_type>, QtPrivate::TypeAndForceComplete<const QString &, std::false_type>, QtPrivate::TypeAndForceComplete<const QString &, std::false_type>, QtPrivate::TypeAndForceComplete<void, std::false_type>, QtPrivate::TypeAndForceComplete<const QString &, std::false_type>, QtPrivate::TypeAndForceComplete<void, std::false_type>, QtPrivate::TypeAndForceComplete<const QString &, std::false_type>, QtPrivate::TypeAndForceComplete<void, std::false_type>, QtPrivate::TypeAndForceComplete<const QString &, std::false_type>, QtPrivate::TypeAndForceComplete<void, std::false_type>, QtPrivate::TypeAndForceComplete<const QString &, std::false_type>
, QtPrivate::TypeAndForceComplete<void, std::false_type>, QtPrivate::TypeAndForceComplete<const QJsonObject &, std::false_type>, QtPrivate::TypeAndForceComplete<void, std::false_type>, QtPrivate::TypeAndForceComplete<const QString &, std::false_type>, QtPrivate::TypeAndForceComplete<bool, std::false_type>, QtPrivate::TypeAndForceComplete<QString, std::false_type>, QtPrivate::TypeAndForceComplete<void, std::false_type>, QtPrivate::TypeAndForceComplete<const QString &, std::false_type>


>,
    nullptr
} };


const QMetaObject *AgentTabWidget::metaObject() const
{
    return QObject::d_ptr->metaObject ? QObject::d_ptr->dynamicMetaObject() : &staticMetaObject;
}

void *AgentTabWidget::qt_metacast(const char *_clname)
{
    if (!_clname) return nullptr;
    if (!strcmp(_clname, qt_meta_stringdata_AgentTabWidget.stringdata0))
        return static_cast<void*>(this);
    return QWidget::qt_metacast(_clname);
}

int AgentTabWidget::qt_metacall(QMetaObject::Call _c, int _id, void **_a)
{
    _id = QWidget::qt_metacall(_c, _id, _a);
    if (_id < 0)
        return _id;
    if (_c == QMetaObject::InvokeMetaMethod) {
        if (_id < 11)
            qt_static_metacall(this, _c, _id, _a);
        _id -= 11;
    } else if (_c == QMetaObject::RegisterMethodArgumentMetaType) {
        if (_id < 11)
            *reinterpret_cast<QMetaType *>(_a[0]) = QMetaType();
        _id -= 11;
    }
    return _id;
}

// SIGNAL 0
void AgentTabWidget::downloadRequested(const DownloadManager::DownloadRecord & _t1)
{
    void *_a[] = { nullptr, const_cast<void*>(reinterpret_cast<const void*>(std::addressof(_t1))) };
    QMetaObject::activate(this, &staticMetaObject, 0, _a);
}

// SIGNAL 1
void AgentTabWidget::renameRequested(const QString & _t1, const QString & _t2)
{
    void *_a[] = { nullptr, const_cast<void*>(reinterpret_cast<const void*>(std::addressof(_t1))), const_cast<void*>(reinterpret_cast<const void*>(std::addressof(_t2))) };
    QMetaObject::activate(this, &staticMetaObject, 1, _a);
}

// SIGNAL 2
void AgentTabWidget::approveRequested(const QString & _t1)
{
    void *_a[] = { nullptr, const_cast<void*>(reinterpret_cast<const void*>(std::addressof(_t1))) };
    QMetaObject::activate(this, &staticMetaObject, 2, _a);
}

// SIGNAL 3
void AgentTabWidget::denyRequested(const QString & _t1)
{
    void *_a[] = { nullptr, const_cast<void*>(reinterpret_cast<const void*>(std::addressof(_t1))) };
    QMetaObject::activate(this, &staticMetaObject, 3, _a);
}

// SIGNAL 4
void AgentTabWidget::deleteRequested(const QString & _t1)
{
    void *_a[] = { nullptr, const_cast<void*>(reinterpret_cast<const void*>(std::addressof(_t1))) };
    QMetaObject::activate(this, &staticMetaObject, 4, _a);
}

// SIGNAL 5
void AgentTabWidget::installerRedownloadRequested(const QString & _t1)
{
    void *_a[] = { nullptr, const_cast<void*>(reinterpret_cast<const void*>(std::addressof(_t1))) };
    QMetaObject::activate(this, &staticMetaObject, 5, _a);
}
QT_WARNING_POP
QT_END_MOC_NAMESPACE
