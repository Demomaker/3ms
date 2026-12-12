/*
 * MainWindow.h - declaration of class MainWindow, the main window of LMMS
 *
 * Copyright (c) 2004-2014 Tobias Doerffel <tobydox/at/users.sourceforge.net>
 *
 * This file is part of LMMS - https://lmms.io
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program (see COPYING); if not, write to the
 * Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA 02110-1301 USA.
 *
 */

#ifndef LMMS_GUI_MAIN_WINDOW_H
#define LMMS_GUI_MAIN_WINDOW_H

#include <QBasicTimer>
#include <QImage>
#include <QPointer>
#include <QTimer>
#include <QList>
#include <QMap>
#include <QSize>
#include <QSizePolicy>
#include <QMainWindow>
#include <QMdiArea>

#include "ConfigManager.h"

class QAction;
class QDomElement;
class QMdiSubWindow;
class QGridLayout;
class QHBoxLayout;
class QSplitter;

namespace lmms
{

namespace gui
{

class PluginView;
class SideBar;
class SubWindow;
class ToolButton;


class MainWindow : public QMainWindow
{
	Q_OBJECT
public:
	QMdiArea* workspace()
	{
		return static_cast<QMdiArea*>(m_workspace);
	}

	QWidget* toolBar()
	{
		return m_toolBar;
	}

	int addWidgetToToolBar( QWidget * _w, int _row = -1, int _col = -1 );
	void addSpacingToToolBar( int _size );
	//! @brief Vertical separator between main-toolbar button groups
	//! (styled via QFrame#toolbarSeparator in the theme).
	void addToolBarSeparator();
	//! @brief Show/hide the browser sidebar (persisted to
	//! ui/sidebarvisible); hiding also closes any open panel.
	void setSideBarVisible( bool visible );
	//! @brief Move the sidebar to the right/left edge of the
	//! workspace (persisted to ui/sidebaronright, applied live).
	void setSideBarOnRight( bool onRight );
	//! @brief (Re)apply the configured workspace background image
	//! (paths/backgroundtheme), scaled to fill the viewport.
	void applyWorkspaceBackground();
	//! @brief Apply CAVA visualizer settings (visibility from
	//! ui/cavaenabled, bars/sensitivity regenerated on restart).
	void applyCavaSettings();
	//! @brief Make @p widget (and its track-container surfaces)
	//! transparent so the workspace background image shows
	//! through dimmed editor layers (saved for restore).
	void applyBackgroundTransparency( QWidget * widget );
	const QPixmap & backgroundPixmap() const { return m_backgroundPixmap; }
	//! @brief Rebuild track grid backgrounds in all editor
	//! containers (background image set/cleared).
	void refreshSubWindowBackgrounds();

	// wrap the widget with a window decoration and add it to the workspace
	LMMS_EXPORT SubWindow* addWindowedWidget(QWidget *w, Qt::WindowFlags windowFlags = QFlag(0));


	void refocus();

	///
	/// \brief	Asks whether changes made to the project are to be saved.
	///
	/// Opens a dialog giving the user the choice to (a) confirm his choice
	/// (such as opening a new file), (b) save the current project before
	/// proceeding or (c) cancel the process.
	///
	/// Every function that replaces the current file (e.g. creates new file,
	/// opens another file...) must call this before and may only proceed if
	/// this function returns true.
	///
	/// \param	stopPlayback whether playback should be stopped upon prompting.  If set to false, the caller should ensure that Engine::getSong()->stop() is called before unloading/loading a song.
	///
	/// \return	true if the user allows the software to proceed, false if they
	///         cancel the action.
	///
	bool mayChangeProject(bool stopPlayback);

	// Auto save timer intervals. The slider in SetupDialog.cpp wants
	// minutes and the rest milliseconds.
	static const int DEFAULT_SAVE_INTERVAL_MINUTES = 2;
	static const int DEFAULT_AUTO_SAVE_INTERVAL = DEFAULT_SAVE_INTERVAL_MINUTES * 60 * 1000;

	static const int m_autoSaveShortTime = 10 * 1000; // 10s short loop

	void autoSaveTimerReset( int msec = ConfigManager::inst()->
					value( "ui", "saveinterval" ).toInt()
						* 60 * 1000 )
	{
		if( msec < m_autoSaveShortTime ) // No 'saveinterval' in .lmmsrc.xml
		{
			msec = DEFAULT_AUTO_SAVE_INTERVAL;
		}
		m_autoSaveTimer.start( msec );
	}

	int getAutoSaveTimerInterval()
	{
		return m_autoSaveTimer.interval();
	}

	enum class SessionState
	{
		Normal,
		Recover
	};

	void setSession( SessionState session )
	{
		m_session = session;
	}

	SessionState getSession()
	{
		return m_session;
	}

	void sessionCleanup();

	void clearKeyModifiers();

	bool isShiftPressed() const { return m_keyMods.m_shift; }

	static void saveWidgetState( QWidget * _w, QDomElement & _de );
	static void restoreWidgetState( QWidget * _w, const QDomElement & _de );
	void setAllSubWindowsDetached(bool detached);
	//! @brief Connect QMdiArea's internal tab bar currentChanged to
	//! explicit subwindow activation (see setTabbedLayout).
	void connectWorkspaceTabBar();
	//! @brief Hide every attached subwindow except @p keep and
	//! re-enable all workspace tabs (Qt disables hidden tabs).
	void hideOtherSubWindows( QMdiSubWindow * keep );
	//! @brief Schedule hideOtherSubWindows(keep) for the next event
	//! loop turn, coalescing bursts (e.g. the tab-bar currentChanged
	//! storm during startup restore): only the latest request runs,
	//! so an earlier timer cannot hide a later keep page.
	void scheduleHideOtherSubWindows( QMdiSubWindow * keep );
	//! @brief Reconcile m_tabOrder with the workspace subwindow
	//! list (drop removed subwindows, append new ones).
	void syncTabOrder();
	//! @brief In tabbed mode, lift a subwindow content's maximum-size
	//! cap and Fixed size policy (originals saved for restore on
	//! leaving tabbed mode) so the page can fill the workspace.
	void liftSubWindowConstraints( QMdiSubWindow * sub );
	void tileWindows();
	void cascadeWindows();
	//! @brief Switch workspace between tabbed (one editor fullscreen
	//! at a time, like browser tabs) and classic sub-window modes.
	void setTabbedLayout(bool tabbed);
	//! @brief Tidy default arrangement: Song Editor maximized and
	//! active, all other editor subwindows hidden (reopen via the
	//! toolbar toggle buttons / Ctrl+1..5 shortcuts).
	void resetWindowLayout();
	//! @brief In tabbed mode, re-run the activation sequence for the
	//! restored active subwindow (lift caps, show, activate,
	//! maximize, deferred hide-others). Without this the first tab
	//! shown after startup can come up blank until switched away
	//! and back. No-op in sub-window mode.
	void settleActiveTabbedSubWindow();
	//! @brief Take every subwindow except @p keep out of the
	//! workspace area (tabs removed; windows reappear on show).
	void removeAllSubWindowsExcept( QMdiSubWindow * keep );

	bool eventFilter(QObject* watched, QEvent* event) override;

signals:
	void detachAllSubWindows(bool detached);

public slots:
	void resetWindowTitle();

	void emptySlot();
	void createNewProject();
	void openProject();
	bool saveProject();
	bool saveProjectAs();
	bool saveProjectAsNewVersion();
	void saveProjectAsDefaultTemplate();
	void removeMissingPlugins();
	void showSettingsDialog();
	void aboutLMMS();
	void help();
	void toggleAutomationEditorWin();
	void togglePatternEditorWin(bool forceShow = false);
	void toggleSongEditorWin();
	void toggleProjectNotesWin();
	void toggleMicrotunerWin();
	void toggleMixerWin();
	void togglePianoRollWin();
	void toggleControllerRack();
	void toggleFullscreen();

	void updatePlayPauseIcons();

	void updateUndoRedoButtons();
	void undo();
	void redo();

	void autoSave();

private slots:
	void onExportProjectMidi();

protected:
	void closeEvent( QCloseEvent * _ce ) override;
	void keyPressEvent( QKeyEvent * _ke ) override;
	void keyReleaseEvent( QKeyEvent * _ke ) override;
	void timerEvent( QTimerEvent * _ev ) override;


private:
	MainWindow();
	MainWindow( const MainWindow & );
	~MainWindow() override;

	void finalize();

	void toggleWindow( QWidget *window, bool forceShow = false );

	void exportProject(bool multiExport = false);
	void handleSaveResult(QString const & filename, bool songSavedSuccessfully);
	bool guiSaveProject();
	bool guiSaveProjectAs( const QString & filename );

	class MovableQMdiArea : public QMdiArea
	{
	public:
		MovableQMdiArea(QWidget* parent = nullptr);
		~MovableQMdiArea() {}
	protected:
		void mousePressEvent(QMouseEvent* event) override;
		void mouseMoveEvent(QMouseEvent* event) override;
		void mouseReleaseEvent(QMouseEvent* event) override;
	private:
		bool m_isBeingMoved;
		int m_lastX;
		int m_lastY;
	};

	MovableQMdiArea * m_workspace;

	QWidget * m_toolBar;
	QGridLayout * m_toolBarLayout;
	SideBar * m_sideBar = nullptr;
	QSplitter * m_workspaceSplitter = nullptr;
	QHBoxLayout * m_workspaceLayout = nullptr;
	QString m_backgroundPath;
	QImage m_backgroundImage;
	QPixmap m_backgroundPixmap;
	QSize m_lastCoverSize;
	bool m_bgTransparencyApplied = false;
	struct SavedWidgetBg
	{
		QBrush windowBrush;
		bool autoFill = false;
	};
	QMap<QPointer<QWidget>, SavedWidgetBg> m_savedWindowBrushes;
	QAction * m_tabbedLayoutAction = nullptr;
	QAction * m_subwindowLayoutAction = nullptr;
	int m_tabBarConnectRetries = 0;
	int m_hideOthersGeneration = 0;
	//! Tab-bar order of subwindows (user-reorderable by dragging
	//! tabs; kept in sync with the workspace's subwindow list)
	QList<QMdiSubWindow *> m_tabOrder;
	//! Open-window sets remembered per workspace layout: switching
	//! layouts restores each layout's own set (tabs present in
	//! tabbed mode vs windows visible in sub-window mode)
	QList<QMdiSubWindow *> m_tabbedOpenSet;
	QList<QMdiSubWindow *> m_subwindowOpenSet;
	// Original maximum sizes/sizes policies of subwindow contents,
	// saved while tabbed mode lifts them so pages can fill the workspace
	QMap<QWidget *, QSize> m_savedMaxSizes;
	QMap<QWidget *, QSizePolicy> m_savedSizePolicies;

	struct keyModifiers
	{
		keyModifiers() :
			m_ctrl( false ),
			m_shift( false ),
			m_alt( false )
		{
		}
		bool m_ctrl;
		bool m_shift;
		bool m_alt;
	} m_keyMods;

	QMenu * m_toolsMenu;
	QAction * m_undoAction;
	QAction * m_redoAction;
	QList<PluginView *> m_tools;

	QBasicTimer m_updateTimer;
	QTimer m_autoSaveTimer;
	int m_autoSaveInterval;

	friend class GuiApplication;

	QMenu * m_viewMenu;

	ToolButton * m_metronomeToggle;

	SessionState m_session;
	
	bool maximized;

private slots:
	void browseHelp();
	void showTool( QAction * _idx );
	void updateViewMenu();
	void updateConfig( QAction * _who );
	void onToggleMetronome();
	void onExportProject();
	void onExportProjectTracks();
	void onImportProject();
	void onSongModified();
	void onProjectFileNameChanged();

signals:
	void periodicUpdate();
	void initProgress(const QString &msg);

} ;

} // namespace gui

} // namespace lmms

#endif // LMMS_GUI_MAIN_WINDOW_H
