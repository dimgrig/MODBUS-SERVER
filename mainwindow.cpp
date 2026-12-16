#include "mainwindow.h"
#include "ui_mainwindow.h"

#include <QLineEdit>
#include <QNetworkProxy>
#include <QScrollArea>

#include <float.h>
#include <locale.h>
#include <climits>

#include "Config.h"
#include <core-lib/Random.h>
#include <core-modbus-lib/ModbusDataConverter.h>
#include <core-modbus-lib/ModbusScale.h>
#include <core-widgets-lib/ConnectionButton.h>

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
    , ui(new Ui::MainWindow)
{
    ui->setupUi(this);

    //qCDebug(logDebug()) << this->ui->dw_batch_parameters->height();

    TestRunner tr;
    RUN_TEST(tr, MacrosesTest);

    this->setFont(QFont("Noto Sans", 10)); //10
    //qCDebug(logDebug()) << this->font();

    QLocale::setDefault(QLocale::Russian);
    QLocale locale = QLocale::system(); // current locale

    m_registersView = new ModbusRegistersViewWidget(ModbusRegistersViewWidget::Role::Server, this);
    m_registersView->setHideEmptyGroups(false);
    m_registersView->setSizePolicy(QSizePolicy::MinimumExpanding, QSizePolicy::MinimumExpanding);
    this->ui->gl->addWidget(m_registersView, 0, 1);
    this->ui->gl->setColumnStretch(0, 0);
    this->ui->gl->setColumnStretch(1, 1);

    connect(m_registersView, &ModbusRegistersViewWidget::registerValueChanged,
            this, [this](const QString& regName, const QVariant& value) {
                const int addr = this->modbus_settings_ui->getSettingsFromUi().MODBUS_ADDRESS;
                if (value.typeId() == QMetaType::Bool) {
                    this->modbus_server->setRegister(addr, regName, value.toBool());
                } else {
                    this->modbus_server->setRegister(addr, regName, value.toDouble());
                }
            });

    connect(m_registersView, &ModbusRegistersViewWidget::registerStringChanged,
            this, [this](const QString& regName, const QString& value) {
                const int addr = this->modbus_settings_ui->getSettingsFromUi().MODBUS_ADDRESS;
                this->modbus_server->setRegisterString(addr, regName, value);
            });

    this->setAttribute(Qt::WA_AlwaysShowToolTips);

    if (QFile(QSS).exists()) {
        QScopedPointer<QFile> styleFile(new QFile(QSS));
        styleFile.data()->open(QFile::ReadOnly);
        QString qssStr = styleFile.data()->readAll();
        styleFile.data()->close();
        this->setStyleSheet(qssStr);
    } else {
        qCDebug(logWarning()) << "style file does not exist";
    }

    setWindowTitle(QString("[*]"));

    this->docks();
    this->mvc();

    this->menu_bar();
    this->tool_bar();

    this->connect_signal_slot();

    this->read_config();

    this->modbus_settings_ui->setObjectName("modbusSettingsUI");
    this->ui->modbus_settings_layout->addWidget(this->modbus_settings_ui, 3, 0, 2, 0);

    modbus_server->set_modbus_settings(this->modbus_settings_ui->getSettingsFromUi());
    modbus_server->connectToHost();
    modbus_settings_ui->set_config(modbus_server->get_config());

    this->modbus_ui();
}

MainWindow::~MainWindow() {
    delete ui;
}

void MainWindow::changeEvent(QEvent *event)
{
    if (event->type() == QEvent::LanguageChange) {
        ui->retranslateUi(this);
    }
}

void MainWindow::closeEvent(QCloseEvent *event) {
    if (okToClearData())
        event->accept();
    else
        event->ignore();

    this->_saveGeometry();

    this->write_config();

    QMainWindow::closeEvent(event);
}

bool MainWindow::eventFilter(QObject *target, QEvent *event) {
    Q_UNUSED(target);
    Q_UNUSED(event);

    return false;
}

void MainWindow::connect_signal_slot() {
    connect(this->modbus_server, &ModbusServer::read_ready, this, &MainWindow::modbus_read);

    connect(this->random_timer, &QTimer::timeout, this, &MainWindow::update_random_registers);
    this->random_timer->start(1000);

    connect(this->modbus_settings_ui, &ModbusSettingsUI::settings_changed, [this](){
        bool connected = modbus_server->isConnected();
        if (connected) {
            modbus_server->disconnectFromHost();
        }
        modbus_server->set_modbus_settings(this->modbus_settings_ui->getSettingsFromUi());
        if (connected) {
            modbus_server->connectToHost();
        }
    });

    connect(this->modbus_settings_ui, &ModbusSettingsUI::poll_timer_changed, [this](int value){
        this->timer->stop();
        this->timer->start(value);
    });

    connect(this->modbus_server, &ModbusServer::on_state_changed, this->modbus_settings_ui, &ModbusSettingsUI::onModbusStateChanged);

    this->modbus_settings_ui->set_reconfig(true);
    connect(this->modbus_settings_ui, &ModbusSettingsUI::config_changed, [this](QString path){
        bool connected = modbus_server->isConnected();
        if (connected) {
            modbus_server->disconnectFromHost();
        }

        modbus_server->set_modbus_config(path);

        if (connected) {
            modbus_server->connectToHost();
        }

        this->modbus_ui();

        QSettings s(CoreConfig::configFile(), QSettings::IniFormat);
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
        s.setIniCodec("UTF-8");
#endif
        s.setValue("modbus-server/LAST_CONFIG", path);
    });
    connect(this->modbus_server, &ModbusServer::config_changed, this->modbus_settings_ui, &ModbusSettingsUI::set_config);

    connect(this->modbus_server, &ModbusServer::host_connected, this, [this]() {
        this->modbus_settings_ui->setSettingsEnabled(false);
    });
    connect(this->modbus_server, &ModbusServer::host_disconnected, this, [this]() {
        this->modbus_settings_ui->setSettingsEnabled(true);
    });
}

void MainWindow::read_config(){
    this->modbus_settings_ui->read_config(cfg.MODBUS_SETTINGS);

    // Загрузка последнего конфига (JSON или CSV), если он сохранён
    // и файл существует. Выполняется до первого connectToHost() в конструкторе,
    // поэтому connect() уже будет с готовыми _mdum/типами.
    QSettings s(CoreConfig::configFile(), QSettings::IniFormat);
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    s.setIniCodec("UTF-8");
#endif
    const QString last = s.value("modbus-server/LAST_CONFIG", QString()).toString();
    if (!last.isEmpty() && QFile::exists(last)) {
        this->modbus_settings_ui->set_config(last);
        this->modbus_server->set_modbus_config(last);
    }
}

void MainWindow::write_config(){
    QSettings config(CoreConfig::configFile(), QSettings::IniFormat);
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    config.setIniCodec("UTF-8"); //Windows-1251
#endif

    config.beginGroup("parameters");
    config.endGroup();

    cfg.MODBUS_SETTINGS = this->modbus_settings_ui->write_config();
}

void MainWindow::menu_bar() {

}

void MainWindow::tool_bar() {
    if (!this->ui->toolbar) {
        return;
    }

    // Общие иконки (connected/connecting/disconnected) — из Core-ресурсов.
    auto* connBtn = new ConnectionButton(this->ui->toolbar);
    connBtn->setObjectName("connBtn");
    connBtn->setToolTip(tr("Подключение"));
    this->ui->toolbar->addWidget(connBtn);

    // Состояния ModbusServer → визуализация кнопки
    connect(this->modbus_server, &ModbusServer::host_connected,
            connBtn, &ConnectionButton::onConnected);
    connect(this->modbus_server, &ModbusServer::host_disconnected,
            connBtn, &ConnectionButton::onDisconnected);
    connect(this->modbus_server, &ModbusServer::host_connecting,
            connBtn, &ConnectionButton::onConnecting);

    // Нажатия кнопки → действия
    connect(connBtn, &ConnectionButton::connectRequested,
            this->modbus_server, &ModbusServer::connectToHost);
    connect(connBtn, &ConnectionButton::disconnectRequested,
            this->modbus_server, &ModbusServer::disconnectFromHost);

    QTimer::singleShot(1000, connBtn, [this, connBtn]() {
        int s = 0;
        switch (this->modbus_server->state()) {
        case QModbusDevice::ConnectedState:  s = 2; break;
        case QModbusDevice::ConnectingState: s = 1; break;
        default:                             s = 0; break;
        }
        connBtn->forceState(s);
    });
}

void MainWindow::auth_users() {

}

void MainWindow::init_auth_users() {

}

void MainWindow::mvc() {

}

void MainWindow::docks() {

}

void MainWindow::_saveGeometry() {

}

void MainWindow::test() {

}

bool MainWindow::okToClearData()
{
    return true;
}

void MainWindow::auth_ok() {

}

void MainWindow::update_random_registers()
{
    if (!m_registersView) return;
    if (!this->ui->cb_random->isChecked()) {
        m_registersView->resetRandomizationBase();
        return;
    }
    m_registersView->applyRandomization(this->ui->dsb_sko->value());
}

void MainWindow::modbus_read(int serverAddress, QString regName, QModbusDataUnit mdu)
{
    Q_UNUSED(serverAddress);
    if (!m_registersView) return;

    // На сервере внешний клиент может изменять только Coils и HoldingRegisters
    if (mdu.registerType() == QModbusDataUnit::Coils ||
        mdu.registerType() == QModbusDataUnit::HoldingRegisters) {
        m_registersView->setRegisterFromUnit(regName, mdu, this->modbus_server->modbus_format());
    }
}

void MainWindow::modbus_ui()
{
    this->_mdum = modbus_server->get_mdum();
    m_registersView->populate(
        this->_mdum,
        modbus_server->get_reg_data_type_m(),
        modbus_server->get_reg_scale_m());
    m_registersView->initDefaultServerValues();
}
