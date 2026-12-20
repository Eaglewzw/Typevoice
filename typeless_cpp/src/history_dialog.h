#pragma once

#include <QDialog>
#include <QListWidget>
#include <QString>

namespace typeless {

class HistoryDialog : public QDialog {
    Q_OBJECT

public:
    explicit HistoryDialog(QWidget* parent = nullptr);

    void addEntry(const QString& timestamp, const QString& language,
                  double elapsed_ms, const QString& text);

private:
    QListWidget* list_ = nullptr;
};

}  // namespace typeless
