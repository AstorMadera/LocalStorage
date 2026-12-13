/*
 * LocalStorage - project folders backup to an external drive
 * File:    activity.h
 * Author:  Astor
 * Created: 12.12.2026   Version: 1.0   Modified: 12.12.2026
 */
#pragma once

#include <QColor>
#include <QPixmap>
#include <QString>
#include <QStringList>

class QPainter;
class QRectF;
struct SetState;

// Activity marks: a rotor while a stage of a sync or a verification of the copy runs (its
// colour tells the stage), a dot for a folder waiting for its turn, a tick or an error sign
// for the result.
namespace activity {
enum Mark {
    None,
    Queued,    // the category waits for its turn in the queue
    Waiting,   // the folder has work later in this stage
    Scan,      // listing files on this computer
    Compare,   // comparing with the copy on the drive
    Copy,      // copying
    Remove,    // removing files deleted on this computer from the copy
    Finish,    // writing the manifest (the list of files of the copy)
    Paused,
    Done,      // synced (or verified) without errors in the last run
    Error,     // errors in the last run
    Verify     // verifying the copy on the drive
};

bool spins(Mark m);
QColor color(Mark m);
// What the mark means, for tooltips and the legend.
QString text(Mark m);
// The mark of a running category (or its folder being processed) for a SetState; paused: the
// category is paused (its run stopping, or held). A check waiting for an idle computer: Waiting.
Mark ofState(const SetState &st, bool paused);

// What runs now, for tooltips: text(m), told apart where one mark means two things (Finish of
// a sync or of a verification of the copy; a check in the background or asked by the user).
QString stageText(const SetState &st, Mark m);
// Folders for a stage text: "A, B, C і ще 2" (max shown, then how many more).
QString foldersText(const QStringList &folders, int max = 3);
// Where a stage runs, as the activity indicator writes it: "Category › folder", else
// "Category (the folders of the run)", else "Category".
QString where(const QString &setName, const QString &folder, const QStringList &runFolders);
// The colour of the "!" on the Error mark: >= 4.5:1 on color(Error) in both schemes.
QColor errorSign();

// angle: rotation of the rotor in degrees.
void paint(QPainter *p, const QRectF &r, Mark m, int angle);
QPixmap pixmap(Mark m, int angle, int size, qreal dpr);
// A coloured square as rich text, for legends.
QString legend(Mark m);
}
