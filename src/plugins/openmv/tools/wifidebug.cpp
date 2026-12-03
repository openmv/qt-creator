/* Copyright (C) 2023-2026 OpenMV, LLC.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 *
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in
 *    the documentation and/or other materials provided with the
 *    distribution.
 * 3. Any redistribution, use, or modification in source or binary form
 *    is done solely for personal benefit and not for any commercial
 *    purpose or for monetary gain. For commercial licensing options,
 *    please contact openmv@openmv.io
 *
 * THIS SOFTWARE IS PROVIDED BY THE LICENSOR AND COPYRIGHT OWNER "AS IS"
 * AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO,
 * THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR
 * PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE LICENSOR OR COPYRIGHT
 * OWNER BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL,
 * EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,
 * PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR
 * PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY
 * OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 * (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

#include "wifidebug.h"
#include "wifiscan.h"

#include "openmvtr.h"

#include <QtWidgets>
#include <QtCore>

#include <coreplugin/icore.h>
#include <utils/hostosinfo.h>
#include <utils/utilsicons.h>

#include "mcp/omvui.h"

#include "omv_netdebug.h"

namespace OpenMV {
namespace Internal {

// The boot.py itself -- the camera-side agent, its config block and the user's code below it -- is
// built and parsed by the openmv-qt library (omv_netdebug.h); this file is the dialog around it.
using omv::OMVNetworkDebug;
using WifiDebugConfig = omv::OMVNetworkDebugConfig;

// ---------------------------------------------------------------------------
// Dialog (built in code -- no .ui)
// ---------------------------------------------------------------------------

class WifiDebugDialog : public QDialog
{
public:

    explicit WifiDebugDialog(const WifiDebugConfig &initial, bool editingExisting, QWidget *parent = nullptr)
        // Pass flags to the QDialog ctor (it adds Qt::Dialog when no window type is set); calling
        // setWindowFlags() with hints-only after construction would demote it to a Qt::Widget.
        : QDialog(parent, Qt::WindowTitleHint | Qt::WindowSystemMenuHint |
                          (Utils::HostOsInfo::isMacHost() ? Qt::WindowType(0) : Qt::WindowCloseButtonHint))
        , m_config(initial)
        , m_editingExisting(editingExisting)
    {
        setWindowTitle(m_editingExisting ? Tr::tr("Edit WiFi Debugging") : Tr::tr("Set Up WiFi Debugging"));
        buildUi();
        loadFrom(initial);
        updateEnabledState();
    }

    WifiDebugConfig config() const { return m_config; }

    void accept() override
    {
        m_config.interface = m_wifiRadio->isChecked() ? WifiDebugConfig::WiFi
                           : m_ethernetRadio->isChecked() ? WifiDebugConfig::Ethernet
                           : WifiDebugConfig::Disabled;
        m_config.ssid = m_ssidCombo->currentText().trimmed();
        m_config.password = m_passwordEdit->text();
        m_config.security = m_securityCombo->currentData().toString();
        m_config.staticIp = m_staticRadio->isChecked();
        m_config.address = m_addressEdit->text().trimmed();
        m_config.netmask = m_netmaskEdit->text().trimmed();
        m_config.gateway = m_gatewayEdit->text().trimmed();
        m_config.dns = m_dnsEdit->text().trimmed();

        if(m_wifiRadio->isChecked() && m_config.ssid.isEmpty())
        {
            OMVUI::warning(this, windowTitle(), Tr::tr("Please enter or select a WiFi network name (SSID)."));
            return;
        }

        QDialog::accept();
    }

private:

    void buildUi()
    {
        QVBoxLayout *root = new QVBoxLayout(this);

        QLabel *intro = new QLabel(m_editingExisting
            ? Tr::tr("Editing this camera's WiFi debugging setup -- this updates the boot.py already on "
                     "the camera, keeping any code you added to it. It brings the network up on "
                     "power-up and advertises the camera to the IDE, so you can connect without a USB "
                     "cable. While WiFi Debugging is active, USB debugging is disabled -- choose "
                     "\"Disabled\" below to turn it off and go back to USB.")
            : Tr::tr("Set up this camera for debugging over the network. This writes a boot.py to the "
                     "camera that brings up its WiFi or Ethernet on power-up and advertises it to the "
                     "IDE, so you can connect to it without a USB cable. While WiFi Debugging is "
                     "active, USB debugging is disabled -- choose \"Disabled\" below to turn it off "
                     "and go back to USB."), this);
        intro->setWordWrap(true);
        root->addWidget(intro);

        // Interface selection.
        QGroupBox *ifaceBox = new QGroupBox(Tr::tr("Connection"), this);
        QHBoxLayout *ifaceLayout = new QHBoxLayout(ifaceBox);
        m_wifiRadio = new QRadioButton(Tr::tr("WiFi"), ifaceBox);
        m_ethernetRadio = new QRadioButton(Tr::tr("Ethernet"), ifaceBox);
        m_disabledRadio = new QRadioButton(Tr::tr("Disabled (USB debugging)"), ifaceBox);
        ifaceLayout->addWidget(m_wifiRadio);
        ifaceLayout->addWidget(m_ethernetRadio);
        ifaceLayout->addWidget(m_disabledRadio);
        ifaceLayout->addStretch();
        root->addWidget(ifaceBox);

        // WiFi settings.
        m_wifiBox = new QGroupBox(Tr::tr("WiFi Network"), this);
        QFormLayout *wifiLayout = new QFormLayout(m_wifiBox);

        m_ssidCombo = new QComboBox(m_wifiBox);
        m_ssidCombo->setEditable(true);
        m_ssidCombo->setInsertPolicy(QComboBox::NoInsert);
        m_ssidCombo->setMinimumWidth(240);
        m_ssidCombo->lineEdit()->setClearButtonEnabled(true);
        m_scanButton = new QPushButton(Tr::tr("Scan"), m_wifiBox);
        QHBoxLayout *ssidRow = new QHBoxLayout;
        ssidRow->setContentsMargins(0, 0, 0, 0);
        ssidRow->addWidget(m_ssidCombo, 1);
        ssidRow->addWidget(m_scanButton);
        wifiLayout->addRow(Tr::tr("Network (SSID):"), ssidRow);

        // Password field matching the Settings Editor: a clear (x) button plus a trailing eye that
        // toggles the masked text.
        m_passwordEdit = new QLineEdit(m_wifiBox);
        m_passwordEdit->setEchoMode(QLineEdit::Password);
        m_passwordEdit->setClearButtonEnabled(true);
        QAction *reveal = m_passwordEdit->addAction(Utils::Icons::EYE_CLOSED_TOOLBAR.icon(), QLineEdit::TrailingPosition);
        reveal->setToolTip(Tr::tr("Show text"));
        connect(reveal, &QAction::triggered, m_passwordEdit, [edit = m_passwordEdit, reveal] {
            const bool hidden = (edit->echoMode() == QLineEdit::Password);
            edit->setEchoMode(hidden ? QLineEdit::Normal : QLineEdit::Password);
            reveal->setIcon(hidden ? Utils::Icons::EYE_OPEN_TOOLBAR.icon() : Utils::Icons::EYE_CLOSED_TOOLBAR.icon());
            reveal->setToolTip(hidden ? Tr::tr("Hide text") : Tr::tr("Show text"));
        });
        wifiLayout->addRow(Tr::tr("Password:"), m_passwordEdit);

        // network.WLAN.SEC_* values (CYW43). "Automatic" omits the security arg so connect() picks
        // it (open if no key, else WPA/WPA2). See network.WLAN docs.
        m_securityCombo = new QComboBox(m_wifiBox);
        m_securityCombo->addItem(Tr::tr("Automatic"), QStringLiteral("auto"));
        m_securityCombo->addItem(Tr::tr("Open (no password)"), QStringLiteral("open"));
        m_securityCombo->addItem(Tr::tr("WPA / WPA2"), QStringLiteral("wpa_wpa2"));
        m_securityCombo->addItem(Tr::tr("WPA3"), QStringLiteral("wpa3"));
        m_securityCombo->addItem(Tr::tr("WPA2 / WPA3"), QStringLiteral("wpa2_wpa3"));
        m_securityCombo->addItem(Tr::tr("WEP (legacy)"), QStringLiteral("wep"));
        wifiLayout->addRow(Tr::tr("Security:"), m_securityCombo);

        root->addWidget(m_wifiBox);

        // IP settings.
        m_ipBox = new QGroupBox(Tr::tr("IP Address"), this);
        QVBoxLayout *ipLayout = new QVBoxLayout(m_ipBox);
        QHBoxLayout *ipModeRow = new QHBoxLayout;
        m_dhcpRadio = new QRadioButton(Tr::tr("Automatic (DHCP)"), m_ipBox);
        m_staticRadio = new QRadioButton(Tr::tr("Static"), m_ipBox);
        ipModeRow->addWidget(m_dhcpRadio);
        ipModeRow->addWidget(m_staticRadio);
        ipModeRow->addStretch();
        ipLayout->addLayout(ipModeRow);

        m_staticWidget = new QWidget(m_ipBox);
        QFormLayout *staticLayout = new QFormLayout(m_staticWidget);
        staticLayout->setContentsMargins(0, 0, 0, 0);
        m_addressEdit = newIpEdit(m_staticWidget);
        m_netmaskEdit = newIpEdit(m_staticWidget);
        m_gatewayEdit = newIpEdit(m_staticWidget);
        m_dnsEdit = newIpEdit(m_staticWidget);
        staticLayout->addRow(Tr::tr("Address:"), m_addressEdit);
        staticLayout->addRow(Tr::tr("Netmask:"), m_netmaskEdit);
        staticLayout->addRow(Tr::tr("Gateway:"), m_gatewayEdit);
        staticLayout->addRow(Tr::tr("DNS:"), m_dnsEdit);
        ipLayout->addWidget(m_staticWidget);

        root->addWidget(m_ipBox);

        QDialogButtonBox *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
        root->addWidget(buttons);

        connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
        connect(m_scanButton, &QPushButton::clicked, this, &WifiDebugDialog::scan);
        connect(m_ssidCombo, &QComboBox::textActivated, this, [this] (const QString &ssid) {
            // Picking a network from the list resets the password to that network's saved one (or
            // clears it if the host has none -- so we never carry another network's password over).
            m_passwordEdit->setText(savedWifiPassword(ssid));
        });
        connect(m_wifiRadio, &QRadioButton::toggled, this, &WifiDebugDialog::updateEnabledState);
        connect(m_ethernetRadio, &QRadioButton::toggled, this, &WifiDebugDialog::updateEnabledState);
        connect(m_disabledRadio, &QRadioButton::toggled, this, &WifiDebugDialog::updateEnabledState);
        connect(m_dhcpRadio, &QRadioButton::toggled, this, &WifiDebugDialog::updateEnabledState);
        connect(m_securityCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &WifiDebugDialog::updateEnabledState);
    }

    static QLineEdit *newIpEdit(QWidget *parent)
    {
        QLineEdit *edit = new QLineEdit(parent);
        // Loose IPv4 validator: four 0-255 octets. (Empty is allowed; required fields are checked
        // by the agent at runtime -- a too-strict validator just frustrates editing.)
        const QString octet = QStringLiteral("(25[0-5]|2[0-4][0-9]|1?[0-9]?[0-9])");
        edit->setValidator(new QRegularExpressionValidator(
            QRegularExpression(QStringLiteral("^%1\\.%1\\.%1\\.%1$").arg(octet)), edit));
        edit->setMinimumWidth(160);
        return edit;
    }

    void loadFrom(const WifiDebugConfig &c)
    {
        m_ethernetRadio->setChecked(c.interface == WifiDebugConfig::Ethernet);
        m_disabledRadio->setChecked(c.interface == WifiDebugConfig::Disabled);
        m_wifiRadio->setChecked((!m_ethernetRadio->isChecked()) && (!m_disabledRadio->isChecked()));

        if(!c.ssid.isEmpty())
        {
            m_ssidCombo->addItem(c.ssid);
        }
        m_ssidCombo->setCurrentText(c.ssid);
        m_passwordEdit->setText(c.password);
        const int secIdx = m_securityCombo->findData(c.security);
        m_securityCombo->setCurrentIndex((secIdx >= 0) ? secIdx : 0);

        m_dhcpRadio->setChecked(!c.staticIp);
        m_staticRadio->setChecked(c.staticIp);
        m_addressEdit->setText(c.address);
        m_netmaskEdit->setText(c.netmask);
        m_gatewayEdit->setText(c.gateway);
        m_dnsEdit->setText(c.dns);
    }

    void updateEnabledState()
    {
        const bool wifi = m_wifiRadio->isChecked();
        const bool networked = wifi || m_ethernetRadio->isChecked(); // i.e. not "Disabled"
        m_wifiBox->setEnabled(wifi);
        // Open networks don't take a password.
        m_passwordEdit->setEnabled(wifi && (m_securityCombo->currentData().toString() != QStringLiteral("open")));
        m_ipBox->setEnabled(networked);
        m_staticWidget->setEnabled(networked && m_staticRadio->isChecked());
    }

    void scan()
    {
        const QString current = m_ssidCombo->currentText().trimmed();
        const QStringList networks = scanWifiNetworks();

        m_ssidCombo->clear();
        m_ssidCombo->addItems(networks);

        if(!current.isEmpty())
        {
            m_ssidCombo->setCurrentText(current); // keep what the user already chose/typed
        }
        else if(!networks.isEmpty())
        {
            // Nothing chosen yet -> default to the network the PC is on (else the first found).
            const QString connected = connectedWifiSsid();
            const int idx = connected.isEmpty() ? -1 : networks.indexOf(connected);
            m_ssidCombo->setCurrentIndex((idx >= 0) ? idx : 0);
            m_passwordEdit->setText(savedWifiPassword(m_ssidCombo->currentText()));
        }

        if(networks.isEmpty())
        {
            OMVUI::information(this, windowTitle(),
                Tr::tr("No WiFi networks were found (this PC may have no WiFi adapter). "
                       "You can type the network name in by hand."));
        }
    }

    WifiDebugConfig m_config;
    bool m_editingExisting = false;

    QRadioButton *m_wifiRadio = nullptr;
    QRadioButton *m_ethernetRadio = nullptr;
    QRadioButton *m_disabledRadio = nullptr;
    QGroupBox *m_wifiBox = nullptr;
    QComboBox *m_ssidCombo = nullptr;
    QPushButton *m_scanButton = nullptr;
    QLineEdit *m_passwordEdit = nullptr;
    QComboBox *m_securityCombo = nullptr;
    QGroupBox *m_ipBox = nullptr;
    QRadioButton *m_dhcpRadio = nullptr;
    QRadioButton *m_staticRadio = nullptr;
    QWidget *m_staticWidget = nullptr;
    QLineEdit *m_addressEdit = nullptr;
    QLineEdit *m_netmaskEdit = nullptr;
    QLineEdit *m_gatewayEdit = nullptr;
    QLineEdit *m_dnsEdit = nullptr;
};

// ---------------------------------------------------------------------------
// Public actions
// ---------------------------------------------------------------------------

void editWifiDebugBootPy(const QString &drivePath, const QString &serialNumber, const ConfigFileWriter &writer)
{
    const QString path = QDir::cleanPath(drivePath + QStringLiteral("/boot.py"));

    WifiDebugConfig config;
    QString userCode;

    QFile file(path);
    const bool existed = file.open(QIODevice::ReadOnly | QIODevice::Text);
    if(existed)
    {
        const QString existing = QString::fromUtf8(file.readAll());
        file.close();

        // Our boot.py: pull the config + the user's code back so we rewrite only the managed region.
        // A plain boot.py: keep all of it as the user's code and prepend our setup above it.
        if(!OMVNetworkDebug::parseBootScript(existing, &config, &userCode))
        {
            userCode = existing;
        }
    }
    // No boot.py yet -> config stays default and userCode empty: we create a fresh one.

    // Always have a serial to bake: an existing config keeps its own; otherwise use the live cam's.
    if(config.serial.isEmpty())
    {
        config.serial = serialNumber;
    }

    WifiDebugDialog dialog(config, existed, Core::ICore::dialogParent());
    if(OMVUI::exec(dialog) != QDialog::Accepted)
    {
        return;
    }

    QString err;
    if(!writer(path, OMVNetworkDebug::bootScript(dialog.config(), userCode).toUtf8(), &err))
    {
        OMVUI::critical(Core::ICore::dialogParent(), Tr::tr("Edit boot.py"),
            Tr::tr("Failed to write boot.py to the camera:\n\n%1").arg(err));
    }
}

} // namespace Internal
} // namespace OpenMV
