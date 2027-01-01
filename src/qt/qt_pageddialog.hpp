#ifndef QT_PAGEDDIALOG_HPP
#define QT_PAGEDDIALOG_HPP

#include <QDialog>
#include <QPointer>
#include <QVector>

namespace Ui {
class PagedDialog;
}

class QStackedWidget;

/* A dialog of pages chosen from a list beside them, with the name and icon
   of the page shown above it: the settings and the preferences. */
class PagedDialog : public QDialog {
    Q_OBJECT

public:
    /* A page's name, and the heading its group has in the list (on each of
       the group's pages; nullptr: none), translated when shown. */
    struct Page {
        const char *name;
        const char *group;
    };

protected:
    /* Fixed size: fits every page, at least defaultSize. */
    PagedDialog(const QString &title, const QSize &defaultSize, const QVector<Page> &pages,
                QWidget *parent = nullptr);
    ~PagedDialog() override;

    QStackedWidget *pageStack() const;
    /* Selects the first page, once the dialog has added its pages. */
    void showFirstPage();
    /* Selects the page at a list index, as a click on it in the list does. */
    void showPage(int index);
    /* Called before the page at a list index is shown. */
    virtual void aboutToShowPage(int index);
    /* Grows the dialog if a page added after it was shown needs more room. */
    void growToFitPages();

    /* Puts a widget beside the dialog's buttons, shown with every page. */
    void setFooterWidget(QWidget *widget);

    /* Beige: shows a field above the list that finds a setting on any page. */
    void setSearchable(const QString &placeholder);

    void showEvent(QShowEvent *event) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    /* A text on a page, and where it is */
    struct Found {
        QString  text;
        QString  hint;  /* more words that find it */
        QString  where; /* "Sound > MIDI" */
        QWidget *widget;
        int      page;
        int      tab;   /* of a QTabWidget widget, -1 for other widgets */
    };

    void updatePageSizes();
    void buildIndex();
    void search(const QString &text);
    void goTo(const Found &found);

    Ui::PagedDialog *ui;
    QSize            defaultSize;
    bool             sized      = false;
    bool             searchable = false;
    QVector<Found>   index;
    QVector<int>     results; /* of the list of results, into index */
};

#endif // QT_PAGEDDIALOG_HPP
