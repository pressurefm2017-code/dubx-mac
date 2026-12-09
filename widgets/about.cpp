#include "about.h"

#include <QCoreApplication>
#include <QString>

#include "revision_utils.hpp"

#include "ui_about.h"

namespace
{
  // CAboutDlg has no Q_OBJECT: the context is named, so that the texts can be translated
  QString text (char const * source)
  {
    return QCoreApplication::translate ("CAboutDlg", source);
  }
}

CAboutDlg::CAboutDlg(QWidget *parent) :
  QDialog(parent),
  ui(new Ui::CAboutDlg)
{
  ui->setupUi(this);

  // The attribution to WSJT-X and its authors and the licence notice below must stay,
  // in every language (GPLv3, section 5; see also TRADEMARK.md).
  ui->labelTxt->setText ("<h2>" + QString {"DUBX by EA8DUB v"
                                             + QCoreApplication::applicationVersion ()
                                             + " " + display_revision ()}.simplified () + "</h2>"

    + text ("DUBX is a modified version of WSJT-X™ that adds the DUB mode <br />"
            "for EME.  Modified by EA8DUB, November 2026.  It is not WSJT-X <br />"
            "and is not supported by the WSJT Development Group.")
    + "<br /><br />"
    + text ("WSJT-X™ implements a number of digital modes designed for <br />"
            "weak-signal Amateur Radio communication.")
    + "<br /><br />"
    + text ("&copy; 2001-2026 by Joe Taylor, K1JT, Bill Somerville, G4WJS, <br />"
            "Steve Franke, K9AN, Nico Palermo, IV3NWV, <br />"
            "Uwe Risse, DG2YCB, Brian Moran, N9ADG, <br />"
            "Roger Rehr, W3SZ, John Nelson, G4KLA, <br />"
            "Charlie Suckling, DL3WDG, Terrell Deppe, KJ5HST,<br />"
            "David Christle, KD0BTO, and Yoshiharu Tsukuura, JP1LRT")
    + "<br /><br />"
    + text ("We gratefully acknowledge contributions from AC6SL, AE4JY,<br />"
            "DF2ET, DJ0OT, DL3WDG, EA4AC, G4KLA, IW3RAB, JA7UDE,<br />"
            "K3WYC, KA1GT, KA6MAL, KA9Q, KB1ZMX, KD6EKQ, KG4IYS, KI7MT,<br />"
            "KK1D, ND0B, PY1ZRJ, PY2SDR, VE1SKY, VK3ACF, VK4BDJ,<br />"
            "VK7MO, VR2UPU, W3DJS, W4TI, W4TV, and W9MDB.")
    + "<br /><br />"
    + text ("DUBX, like WSJT-X™, is licensed under the terms of Version 3 <br />"
            "of the GNU General Public License (GPL)")
    + " <br /><br />"
    "<a href=" TO_STRING__ (PROJECT_HOMEPAGE) ">"
    "<img src=\":/icon_128x128.png\" /></a>"
    "<a href=\"https://www.gnu.org/licenses/gpl-3.0.txt\">"
    "<img src=\":/gpl-v3-logo.svg\" height=\"80\" /><br />"
    "https://www.gnu.org/licenses/gpl-3.0.txt</a>");
}

CAboutDlg::~CAboutDlg()
{
}
