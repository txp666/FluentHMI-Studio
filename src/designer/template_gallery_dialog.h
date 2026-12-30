#pragma once

#include "runtime/app_dialog.h"

#include <QtCore/QList>
#include <QtCore/QString>
#include <QtCore/QStringList>

namespace FluentQt {
class CaptionLabel;
} // namespace FluentQt

namespace fhmi {

class TemplateGalleryDialog : public AppDialog
{
    Q_OBJECT

  public:
    struct TemplateEntry
    {
        QString id;
        QString title;
        QString category;
        QString description;
        QStringList tags;
        QString filePath;
        bool featured = false;
    };

    static QString findExamplesRoot();
    static QList<TemplateEntry> defaultTemplates(const QString &examplesRoot = QString());

    explicit TemplateGalleryDialog(const QList<TemplateEntry> &entries = defaultTemplates(),
                                   QWidget *parent = nullptr);

    QString selectedTemplatePath() const;
    int selectedIndex() const { return m_selectedIndex; }

  private:
    void selectIndex(int index);

    QList<TemplateEntry> m_entries;
    QList<QWidget *> m_cards;
    FluentQt::CaptionLabel *m_statusLabel = nullptr;
    int m_selectedIndex = -1;
};

} // namespace fhmi
