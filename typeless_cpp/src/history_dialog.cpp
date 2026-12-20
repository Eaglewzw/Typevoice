#include "history_dialog.h"

#include <QApplication>
#include <QClipboard>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

namespace typeless {

HistoryDialog::HistoryDialog(QWidget* parent) : QDialog(parent) {
    setWindowTitle(QStringLiteral("QwenTypeless — Dictation History"));
    resize(520, 420);
    setStyleSheet(R"(
        QDialog { background-color: #18181b; color: #f4f4f5; }
        QLabel { color: #a1a1aa; font-size: 12px; }
        QListWidget {
            background-color: #27272a;
            color: #f4f4f5;
            border: 1px solid #3f3f46;
            border-radius: 8px;
            padding: 4px;
            font-size: 13px;
        }
        QListWidget::item {
            padding: 8px;
            border-bottom: 1px solid #3f3f46;
        }
        QListWidget::item:selected {
            background-color: #3f3f46;
            color: #ffffff;
        }
        QPushButton {
            background-color: #3f3f46;
            color: #f4f4f5;
            border: none;
            border-radius: 6px;
            padding: 6px 14px;
            font-size: 12px;
        }
        QPushButton:hover { background-color: #52525b; }
    )");

    auto* layout = new QVBoxLayout(this);
    auto* hint = new QLabel(QStringLiteral("Double-click any entry to copy to clipboard."), this);
    layout->addWidget(hint);

    list_ = new QListWidget(this);
    list_->setWordWrap(true);
    layout->addWidget(list_);

    auto* buttons = new QHBoxLayout();
    auto* copy_btn = new QPushButton(QStringLiteral("Copy Selected"), this);
    auto* clear_btn = new QPushButton(QStringLiteral("Clear"), this);
    auto* close_btn = new QPushButton(QStringLiteral("Close"), this);
    buttons->addWidget(copy_btn);
    buttons->addWidget(clear_btn);
    buttons->addStretch();
    buttons->addWidget(close_btn);
    layout->addLayout(buttons);

    auto copySelected = [this]() {
        if (auto* item = list_->currentItem()) {
            const QString raw = item->data(Qt::UserRole).toString();
            if (!raw.isEmpty()) {
                QApplication::clipboard()->setText(raw);
            }
        }
    };

    connect(copy_btn, &QPushButton::clicked, this, copySelected);
    connect(list_, &QListWidget::itemDoubleClicked, this, [copySelected](QListWidgetItem*) {
        copySelected();
    });
    connect(clear_btn, &QPushButton::clicked, list_, &QListWidget::clear);
    connect(close_btn, &QPushButton::clicked, this, &QDialog::hide);
}

void HistoryDialog::addEntry(const QString& timestamp, const QString& language,
                             double elapsed_ms, const QString& text) {
    const QString lang = language.isEmpty() ? QStringLiteral("auto") : language;
    const QString display = QString("[%1 | %2 | %3 ms]\n%4")
                                .arg(timestamp, lang)
                                .arg(static_cast<int>(elapsed_ms))
                                .arg(text);
    auto* item = new QListWidgetItem(display);
    item->setData(Qt::UserRole, text);
    list_->insertItem(0, item);
    list_->setCurrentRow(0);
}

}  // namespace typeless
