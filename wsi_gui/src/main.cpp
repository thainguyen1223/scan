#include "mainwindow.h"
#include <QApplication>
#include <QStyleFactory>
#include <QFont>
#include <QIcon>

int main(int argc, char *argv[]) {
    QApplication app(argc, argv);

    // Set application info
    app.setApplicationName("ABT Scanner");
    app.setApplicationVersion("2.0.0");
    app.setOrganizationName("ABT");
    app.setOrganizationDomain("abt.local");

    // Set application icon
    app.setWindowIcon(QIcon(":/icons/abtscanner.png"));

    // Use Fusion style for consistent cross-platform look
    app.setStyle(QStyleFactory::create("Fusion"));

    // Modern font
    QFont appFont("Segoe UI", 9);
    appFont.setHintingPreference(QFont::PreferFullHinting);
    app.setFont(appFont);

    // Refined dark palette
    QPalette darkPalette;
    darkPalette.setColor(QPalette::Window, QColor(40, 42, 48));
    darkPalette.setColor(QPalette::WindowText, QColor(224, 224, 224));
    darkPalette.setColor(QPalette::Base, QColor(30, 32, 36));
    darkPalette.setColor(QPalette::AlternateBase, QColor(45, 47, 53));
    darkPalette.setColor(QPalette::ToolTipBase, QColor(50, 52, 58));
    darkPalette.setColor(QPalette::ToolTipText, QColor(224, 224, 224));
    darkPalette.setColor(QPalette::Text, QColor(224, 224, 224));
    darkPalette.setColor(QPalette::Button, QColor(50, 52, 58));
    darkPalette.setColor(QPalette::ButtonText, QColor(224, 224, 224));
    darkPalette.setColor(QPalette::BrightText, QColor(255, 100, 100));
    darkPalette.setColor(QPalette::Link, QColor(86, 156, 214));
    darkPalette.setColor(QPalette::Highlight, QColor(0, 120, 212));
    darkPalette.setColor(QPalette::HighlightedText, Qt::white);
    darkPalette.setColor(QPalette::Disabled, QPalette::Text, QColor(128, 128, 128));
    darkPalette.setColor(QPalette::Disabled, QPalette::ButtonText, QColor(128, 128, 128));
    darkPalette.setColor(QPalette::Mid, QColor(60, 62, 68));
    darkPalette.setColor(QPalette::Dark, QColor(35, 37, 42));
    darkPalette.setColor(QPalette::Shadow, QColor(20, 20, 24));
    app.setPalette(darkPalette);

    // Comprehensive modern stylesheet
    app.setStyleSheet(R"(

    /* ── Global ── */
    * {
        outline: none;
    }

    /* ── Main Window ── */
    QMainWindow {
        background-color: #282a30;
    }
    QMainWindow::separator {
        width: 2px;
        height: 2px;
        background: #3a3c44;
    }
    QMainWindow::separator:hover {
        background: #606068;
    }

    /* ── Menu Bar ── */
    QMenuBar {
        background-color: #22242a;
        border-bottom: 1px solid #33353c;
        padding: 2px 0px;
        spacing: 1px;
    }
    QMenuBar::item {
        padding: 5px 12px;
        border-radius: 4px;
        color: #b0b0b0;
    }
    QMenuBar::item:selected {
        background-color: #3a3c44;
        color: #e0e0e0;
    }
    QMenuBar::item:pressed {
        background-color: #4a4c54;
        color: #ffffff;
    }

    /* ── Menus ── */
    QMenu {
        background-color: #2d2f36;
        border: 1px solid #44464e;
        border-radius: 6px;
        padding: 4px 0px;
    }
    QMenu::item {
        padding: 6px 28px 6px 24px;
        color: #d0d0d0;
    }
    QMenu::item:selected {
        background-color: #3e4048;
        color: #ffffff;
        border-radius: 4px;
        margin: 0px 4px;
    }
    QMenu::separator {
        height: 1px;
        background: #3a3c44;
        margin: 4px 12px;
    }

    /* ── Toolbars ── */
    QToolBar {
        background-color: #22242a;
        border-bottom: 1px solid #33353c;
        padding: 3px 6px;
        spacing: 2px;
    }
    QToolBar::separator {
        width: 1px;
        background: #3a3c44;
        margin: 4px 6px;
    }
    QToolBar QToolButton {
        background-color: transparent;
        border: 1px solid transparent;
        border-radius: 4px;
        padding: 5px 12px;
        color: #b0b0b0;
    }
    QToolBar QToolButton:hover {
        background-color: #3a3c44;
        color: #e0e0e0;
    }
    QToolBar QToolButton:pressed {
        background-color: #4a4c54;
        color: #ffffff;
    }

    /* ── Dock Widgets ── */
    QDockWidget {
        font-weight: bold;
        color: #b0b0b0;
    }
    QDockWidget::title {
        background-color: #22242a;
        border-bottom: 1px solid #3a3c44;
        padding: 7px 12px;
        text-align: left;
    }
    QDockWidget::close-button, QDockWidget::float-button {
        background: transparent;
        border: none;
        padding: 2px;
    }
    QDockWidget::close-button:hover, QDockWidget::float-button:hover {
        background: #3a3c44;
        border-radius: 3px;
    }

    /* ── Tabs (docked widgets) ── */
    QTabBar::tab {
        background-color: #2a2c32;
        border: 1px solid #3a3c44;
        border-bottom: none;
        padding: 6px 16px;
        margin-right: 2px;
        border-top-left-radius: 4px;
        border-top-right-radius: 4px;
        color: #909090;
    }
    QTabBar::tab:selected {
        background-color: #282a30;
        color: #e0e0e0;
        border-bottom: 2px solid #808890;
    }
    QTabBar::tab:hover:!selected {
        background-color: #34363c;
        color: #c0c0c0;
    }

    /* ── Group Boxes ── */
    QGroupBox {
        font-weight: 600;
        font-size: 10px;
        color: #909098;
        border: 1px solid #34363c;
        border-radius: 6px;
        margin-top: 12px;
        padding-top: 12px;
        background-color: #2a2c32;
    }
    QGroupBox::title {
        subcontrol-origin: margin;
        subcontrol-position: top left;
        left: 10px;
        padding: 0px 6px;
        color: #909098;
    }

    /* ── Buttons ── */
    QPushButton {
        background-color: #383a42;
        border: 1px solid #484a52;
        border-radius: 4px;
        padding: 5px 14px;
        color: #d0d0d0;
        min-height: 18px;
    }
    QPushButton:hover {
        background-color: #44464e;
        border-color: #58585e;
        color: #e8e8e8;
    }
    QPushButton:pressed {
        background-color: #505058;
        color: #ffffff;
    }
    QPushButton:disabled {
        background-color: #2a2c32;
        border-color: #34363c;
        color: #585858;
    }

    /* ── Primary action button ── */
    QPushButton[cssClass="primary"] {
        background-color: #3a6a9a;
        border-color: #486888;
        color: #e8e8e8;
    }
    QPushButton[cssClass="primary"]:hover {
        background-color: #457aaa;
        border-color: #5080a0;
    }
    QPushButton[cssClass="primary"]:pressed {
        background-color: #305880;
    }

    /* ── Success button ── */
    QPushButton[cssClass="success"] {
        background-color: #3a7050;
        border-color: #346848;
        color: #e0e0e0;
    }
    QPushButton[cssClass="success"]:hover {
        background-color: #448060;
        border-color: #3a7050;
    }
    QPushButton[cssClass="success"]:pressed {
        background-color: #2e5e40;
    }
    QPushButton[cssClass="success"]:disabled {
        background-color: #2a3430;
        border-color: #303c36;
        color: #585858;
    }

    /* ── Danger button ── */
    QPushButton[cssClass="danger"] {
        background-color: #8a3a3a;
        border-color: #7a3030;
        color: #e0e0e0;
    }
    QPushButton[cssClass="danger"]:hover {
        background-color: #9a4545;
        border-color: #8a3a3a;
    }
    QPushButton[cssClass="danger"]:pressed {
        background-color: #703030;
    }
    QPushButton[cssClass="danger"]:disabled {
        background-color: #342828;
        border-color: #3c2e2e;
        color: #585858;
    }

    /* ── Input fields ── */
    QLineEdit, QSpinBox, QDoubleSpinBox, QComboBox {
        background-color: #1e2026;
        border: 1px solid #3a3c44;
        border-radius: 4px;
        padding: 4px 8px;
        color: #d0d0d0;
        selection-background-color: #3a6a9a;
        min-height: 20px;
    }
    QLineEdit:focus, QSpinBox:focus, QDoubleSpinBox:focus, QComboBox:focus {
        border-color: #5a6a7a;
    }
    QLineEdit:disabled, QSpinBox:disabled, QDoubleSpinBox:disabled, QComboBox:disabled {
        background-color: #252730;
        color: #585858;
        border-color: #2e3036;
    }

    /* ── ComboBox dropdown ── */
    QComboBox::drop-down {
        border: none;
        width: 24px;
        border-left: 1px solid #3a3c44;
    }
    QComboBox QAbstractItemView {
        background-color: #2d2f36;
        border: 1px solid #44464e;
        selection-background-color: #3e4048;
        selection-color: #ffffff;
        padding: 2px;
    }

    /* ── SpinBox buttons ── */
    QSpinBox::up-button, QDoubleSpinBox::up-button,
    QSpinBox::down-button, QDoubleSpinBox::down-button {
        background-color: #383a42;
        border: none;
        width: 16px;
    }
    QSpinBox::up-button:hover, QDoubleSpinBox::up-button:hover,
    QSpinBox::down-button:hover, QDoubleSpinBox::down-button:hover {
        background-color: #48484e;
    }

    /* ── Checkboxes ── */
    QCheckBox {
        spacing: 8px;
        color: #d0d0d0;
    }
    QCheckBox::indicator {
        width: 16px;
        height: 16px;
        border-radius: 3px;
        border: 1px solid #50525a;
        background-color: #1e2026;
    }
    QCheckBox::indicator:checked {
        background-color: #4a6a8a;
        border-color: #4a6a8a;
    }
    QCheckBox::indicator:hover {
        border-color: #6a7a8a;
    }

    /* ── Sliders ── */
    QSlider::groove:horizontal {
        height: 3px;
        background: #3a3c44;
        border-radius: 1px;
    }
    QSlider::handle:horizontal {
        background: #808890;
        width: 14px;
        height: 14px;
        margin: -5px 0;
        border-radius: 7px;
    }
    QSlider::handle:horizontal:hover {
        background: #90989e;
    }
    QSlider::sub-page:horizontal {
        background: #606870;
        border-radius: 1px;
    }

    /* ── Progress Bar ── */
    QProgressBar {
        background-color: #1e2026;
        border: 1px solid #3a3c44;
        border-radius: 3px;
        text-align: center;
        color: #d0d0d0;
        height: 14px;
        font-size: 9px;
    }
    QProgressBar::chunk {
        background-color: #4a6a8a;
        border-radius: 2px;
    }

    /* ── Scroll Bars ── */
    QScrollBar:vertical {
        background: transparent;
        width: 8px;
        margin: 0;
    }
    QScrollBar::handle:vertical {
        background: #44464e;
        border-radius: 4px;
        min-height: 30px;
    }
    QScrollBar::handle:vertical:hover {
        background: #58585e;
    }
    QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical {
        height: 0px;
    }
    QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical {
        background: transparent;
    }
    QScrollBar:horizontal {
        background: transparent;
        height: 8px;
        margin: 0;
    }
    QScrollBar::handle:horizontal {
        background: #44464e;
        border-radius: 4px;
        min-width: 30px;
    }
    QScrollBar::handle:horizontal:hover {
        background: #58585e;
    }
    QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal {
        width: 0px;
    }
    QScrollBar::add-page:horizontal, QScrollBar::sub-page:horizontal {
        background: transparent;
    }

    /* ── Status Bar ── */
    QStatusBar {
        background-color: #22242a;
        border-top: 1px solid #33353c;
        color: #a0a0a0;
        font-size: 10px;
        min-height: 22px;
    }
    QStatusBar::item {
        border: none;
    }
    QStatusBar QLabel {
        color: #a0a0a0;
        padding: 0px 6px;
        font-size: 10px;
    }

    /* ── Tooltips ── */
    QToolTip {
        background-color: #2d2f36;
        border: 1px solid #48484e;
        border-radius: 4px;
        padding: 5px 8px;
        color: #d0d0d0;
        font-size: 10px;
    }

    /* ── Dialog ── */
    QDialog {
        background-color: #282a30;
    }

    /* ── Tab Widget (settings dialog etc.) ── */
    QTabWidget::pane {
        border: 1px solid #3a3c44;
        border-radius: 4px;
        background-color: #2a2c32;
    }

    /* ── Form Labels ── */
    QLabel {
        color: #b8b8b8;
    }

    /* ── Special Labels ── */
    QLabel[cssClass="value-large"] {
        font-size: 18px;
        font-weight: bold;
        color: #a0b0a0;
    }
    QLabel[cssClass="status-good"] {
        color: #80a880;
        font-weight: bold;
    }

    )");

    // Create and show main window
    MainWindow mainWindow;
    mainWindow.show();

    return app.exec();
}
