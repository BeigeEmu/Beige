/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          The VM Manager's details pane, whichever design draws it: the
 *          Workbench (VMManagerDetails) or the classic one
 *          (VMManagerClassicDetails), chosen in the manager's preferences.
 */
#ifndef QT_VMMANAGER_DETAILSPANE_H
#define QT_VMMANAGER_DETAILSPANE_H

#include <QWidget>

class VMManagerSystem;

class VMManagerDetailsPane : public QWidget {
    Q_OBJECT

public:
    using QWidget::QWidget;
    virtual void reset()                                      = 0;
    virtual void updateData(VMManagerSystem *passed_sysconfig) = 0;
    virtual void updateStyle() { } /* only the Windows builds restyle */

signals:
    /* The links of the welcome screen, shown while there is no machine */
    void newMachineRequested();
    void addExistingRequested();
    /* Beige: the "more" button's menu is about to open: fill it */
    void machineMenuRequested(class QMenu *menu);

protected:
    static QString welcomeText()
    {
        return QStringLiteral("<h1>%1</h1><p>%2</p>")
            .arg(tr("Welcome to Beige!"),
                 tr("To get started, <a href=\"#newmachine\">create a new machine</a> or <a href=\"#addexisting\">add an existing one</a>."));
    }
    void welcomeLink(const QString &link)
    {
        if (link == QLatin1String("#addexisting"))
            emit addExistingRequested();
        else
            emit newMachineRequested();
    }
};

/* True when this process shows the classic design: [Manager] classic_design
   as it was when the manager window first asked, so a change in the
   preferences takes effect at the manager's next start */
bool vmmClassicDesign();

#endif
