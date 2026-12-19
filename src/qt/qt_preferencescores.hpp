/*
 * Beige: Preferences > Cores -- which of two versions of an emulation core the machine uses.
 */
#ifndef QT_PREFERENCESCORES_HPP
#define QT_PREFERENCESCORES_HPP

#include <QWidget>

class QRadioButton;

class PreferencesCores : public QWidget {
    Q_OBJECT

public:
    explicit PreferencesCores(QWidget *parent = nullptr);

    void save();

private:
    QRadioButton *vgaOld;
};

#endif // QT_PREFERENCESCORES_HPP
