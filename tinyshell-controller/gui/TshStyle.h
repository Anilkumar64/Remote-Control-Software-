#pragma once
#include <QColor>
#include <QString>

namespace TshStyle {

// ── Backgrounds ───────────────────────────────────────────────────────────────
static const QColor BG_BASE    {"#090d14"};
static const QColor BG_SIDEBAR {"#0b1120"};
static const QColor BG_CARD    {"#0f1623"};
static const QColor BG_CARD2   {"#121a2a"};
static const QColor BG_INPUT   {"#0d1525"};
static const QColor BG_HOVER   {"#162032"};

// ── Accent ────────────────────────────────────────────────────────────────────
static const QColor ACCENT       {"#3b82f6"};
static const QColor ACCENT_DIM   {"#3b82f628"};
static const QColor ACCENT_BRIGHT{"#60a5fa"};

// ── Status ────────────────────────────────────────────────────────────────────
static const QColor SUCCESS {"#22c55e"};
static const QColor WARNING {"#f59e0b"};
static const QColor DANGER  {"#ef4444"};
static const QColor INFO    {"#06b6d4"};

// ── Text ──────────────────────────────────────────────────────────────────────
static const QColor TEXT_PRIMARY  {"#e2e8f0"};
static const QColor TEXT_SECONDARY{"#64748b"};
static const QColor TEXT_MUTED    {"#334155"};

// ── Borders ───────────────────────────────────────────────────────────────────
static const QColor BORDER      {"#1e2d45"};
static const QColor BORDER_HOVER{"#3b82f6"};

inline QString appStyleSheet() {
  return R"(

QMainWindow, QDialog {
    background-color: #090d14;
}

QWidget {
    color: #e2e8f0;
    font-family: "Inter", "Segoe UI", "SF Pro Text", system-ui, sans-serif;
    font-size: 13px;
}

QWidget#sidebar {
    background: #0b1120;
    border-right: 1px solid #1e2d45;
}

QLabel { color: #e2e8f0; background: transparent; }

QLineEdit, QPlainTextEdit, QTextEdit, QSpinBox, QComboBox {
    background: #0d1525;
    color: #e2e8f0;
    border: 1px solid #1e2d45;
    border-radius: 7px;
    padding: 7px 11px;
    selection-background-color: #3b82f633;
}
QLineEdit:focus, QPlainTextEdit:focus, QTextEdit:focus {
    border-color: #3b82f655;
    background: #0f1623;
}
QLineEdit[readOnly="true"], QPlainTextEdit[readOnly="true"] {
    background: #0b1120;
    color: #64748b;
    border-color: #1e2d45;
}

QPushButton {
    background: #0f1623;
    color: #e2e8f0;
    border: 1px solid #3b82f640;
    border-radius: 7px;
    padding: 7px 16px;
    font-weight: 500;
}
QPushButton:hover  { background: #162032; border-color: #3b82f6; color: #60a5fa; }
QPushButton:pressed{ background: #0b1120; }
QPushButton:disabled { background: #0d1525; color: #334155; border-color: #1e2d45; }

QPushButton[class="primary"], QPushButton[role="primary"] {
    background: #3b82f6;
    color: #ffffff;
    border: none;
    font-weight: 700;
}
QPushButton[class="primary"]:hover, QPushButton[role="primary"]:hover   { background: #60a5fa; }
QPushButton[class="primary"]:pressed, QPushButton[role="primary"]:pressed { background: #2563eb; }
QPushButton[class="primary"]:disabled, QPushButton[role="primary"]:disabled{ background: #1e2d45; color: #334155; }

QPushButton[class="danger"], QPushButton[role="danger"] {
    background: transparent;
    color: #ef4444;
    border: 1px solid #ef444455;
}
QPushButton[class="danger"]:hover, QPushButton[role="danger"]:hover { background: #ef444415; border-color: #ef4444; }

QPushButton[role="success"] {
    background: #22c55e18;
    color: #22c55e;
    border: 1px solid #22c55e55;
}
QPushButton[role="success"]:hover { background: #22c55e25; border-color: #22c55e; }

QTableWidget {
    background: #0f1623;
    alternate-background-color: #0d1525;
    color: #e2e8f0;
    gridline-color: #1e2d45;
    border: 1px solid #1e2d45;
    border-radius: 10px;
}
QTableWidget::item { padding: 6px 10px; }
QTableWidget::item:selected { background: #3b82f622; color: #e2e8f0; }
QTableWidget::item:hover { background: #162032; }
QHeaderView::section {
    background: #0b1120;
    color: #64748b;
    border: none;
    border-bottom: 1px solid #3b82f633;
    padding: 8px 12px;
    font-size: 10px;
    font-weight: 700;
    letter-spacing: 1.2px;
    text-transform: uppercase;
}

QTabBar::tab {
    background: transparent;
    color: #334155;
    border: none;
    padding: 10px 18px;
    font-weight: 600;
    font-size: 12px;
}
QTabBar::tab:selected { color: #e2e8f0; border-bottom: 2px solid #3b82f6; }
QTabBar::tab:hover:!selected { color: #64748b; }
QTabWidget::pane { border: none; background: transparent; }

QScrollBar:vertical {
    background: #090d14; width: 7px; margin: 0; border-radius: 4px;
}
QScrollBar::handle:vertical {
    background: #1e2d45; border-radius: 4px; min-height: 28px;
}
QScrollBar::handle:vertical:hover { background: #3b82f640; }
QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }
QScrollBar:horizontal {
    background: #090d14; height: 7px; margin: 0; border-radius: 4px;
}
QScrollBar::handle:horizontal {
    background: #1e2d45; border-radius: 4px; min-width: 28px;
}
QScrollBar::handle:horizontal:hover { background: #3b82f640; }
QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { width: 0; }

QProgressBar {
    background: #0d1525;
    border: 1px solid #1e2d45;
    border-radius: 5px;
    height: 5px;
    color: transparent;
}
QProgressBar::chunk { background: #3b82f6; border-radius: 5px; }

QStatusBar {
    background: #0b1120;
    color: #64748b;
    border-top: 1px solid #1e2d45;
    font-family: "JetBrains Mono", "Fira Code", monospace;
    font-size: 11px;
    padding: 2px 8px;
}

QToolTip {
    background: #0f1623;
    color: #e2e8f0;
    border: 1px solid #3b82f644;
    border-radius: 5px;
    padding: 5px 9px;
    font-size: 12px;
}

QMessageBox { background: #0f1623; }
QMessageBox QLabel { color: #e2e8f0; padding: 8px; }

QSplitter::handle { background: #1e2d45; width: 1px; height: 1px; }

  )";
}

} // namespace TshStyle
