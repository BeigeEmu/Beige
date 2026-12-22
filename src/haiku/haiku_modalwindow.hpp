/*
 * Beige    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the Beige distribution.
 *
 *          Native Haiku frontend: the base of the modal dialogs, and small
 *          message helpers.
 *
 * Authors: Marcos Alves
 *
 *          Copyright 2026 Marcos Alves.
 */
#ifndef HAIKU_MODALWINDOW_HPP
#define HAIKU_MODALWINDOW_HPP

#include <Alert.h>
#include <OS.h>
#include <Window.h>

#include <string>

#include "haiku_dialogs.hpp"
#include "haiku_mainwindow.hpp"

/* A window that releases a semaphore when it goes away, so its creator can
   wait for it with haiku_run_modal(). */
class ModalWindow : public BWindow {
public:
    ModalWindow(BWindow *parent, const char *title, uint32 flags = B_NOT_ZOOMABLE | B_NOT_RESIZABLE)
        : BWindow(BRect(0, 0, 100, 100), title, B_TITLED_WINDOW_LOOK, B_MODAL_SUBSET_WINDOW_FEEL,
                  flags | B_AUTO_UPDATE_SIZE_LIMITS | B_ASYNCHRONOUS_CONTROLS | B_CLOSE_ON_ESCAPE)
        , done(create_sem(0, "Beige modal dialog"))
        , parent(parent)
    {
        haiku_set_modal_parent(this, parent);
    }

    ~ModalWindow() override { release_sem(done); }

    void Go()
    {
        if (parent != nullptr)
            CenterIn(parent->Frame());
        else
            CenterOnScreen();
        /* Over the machine's window it frees the mouse and, with "pause on
           dialogs", pauses the emulation. */
        MainWindow *main = dynamic_cast<MainWindow *>(parent);
        if (main != nullptr)
            main->BeginDialog();
        haiku_run_modal(this, parent, done);
        if (main != nullptr)
            main->EndDialog();
    }

protected:
    sem_id   done;
    BWindow *parent;
};

/* A message with an OK button; waits for it. */
void haiku_message(const std::string &title, const std::string &text, alert_type type);

/* A question; returns the number of the button pressed, from 0. Escape is
   button 0, which should be the one that changes nothing. */
int32 haiku_question(const std::string &title, const std::string &text, const char *button0, const char *button1,
                     const char *button2 = nullptr, alert_type type = B_WARNING_ALERT);

/* A short notice that needs no answer (Qt's MainWindow::showToast()). */
void haiku_toast(const std::string &title, const std::string &text);

/* A name and one line of text to enter. False on Cancel. */
bool haiku_text_dialog(BWindow *parent, const char *title, const char *label, std::string *text);

#endif
