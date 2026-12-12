/*
 * MainWindow.cpp - implementation of LMMS-main-window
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

#include "MainWindow.h"

#include <QApplication>
#include <QCloseEvent>
#include <QDesktopServices>
#include <QDomElement>
#include <QFileInfo>
#include <QMdiArea>
#include <QTabBar>
#include <QTimer>
#include <QUrl>
#include <QMenuBar>
#include <QMessageBox>
#include <QFrame>
#include <QShortcut>
#include <QSplitter>

#include "AboutDialog.h"
#include "AutomationEditor.h"
#include "ControllerRackView.h"
#include "DeprecationHelper.h"
#include "embed.h"
#include "DummyEffect.h"
#include "DummyInstrument.h"
#include "EffectChain.h"
#include "Engine.h"
#include "InstrumentTrack.h"
#include "Mixer.h"
#include "PatternStore.h"
#include "SampleTrack.h"
#include "ExportProjectDialog.h"
#include "FileBrowser.h"
#include "FileDialog.h"
#include "Metronome.h"
#include "MixerView.h"
#include "CavaVisualizerWidget.h"
#include "GuiApplication.h"
#include "ImportFilter.h"
#include "InstrumentTrackView.h"
#include "InstrumentTrackWindow.h"
#include "MicrotunerConfig.h"
#include "PathUtil.h"
#include "PatternEditor.h"
#include "PianoRoll.h"
#include "PianoView.h"
#include "PluginBrowser.h"
#include "PluginFactory.h"
#include "PluginView.h"
#include "ProjectJournal.h"
#include "ProjectNotes.h"
#include "ProjectRenderer.h"
#include "RecentProjectsMenu.h"
#include "RemotePluginBase.h"
#include "SetupDialog.h"
#include "SideBar.h"
#include "SongEditor.h"
#include "SubWindow.h"
#include "TemplatesMenu.h"
#include "TextFloat.h"
#include "ToolButton.h"
#include "ToolPlugin.h"
#include "VersionedSaveDialog.h"

#include "lmmsversion.h"


namespace lmms::gui
{


MainWindow::MainWindow() :
	m_workspace( nullptr ),
	m_toolsMenu( nullptr ),
	m_autoSaveTimer( this ),
	m_viewMenu( nullptr ),
	m_metronomeToggle( 0 ),
	m_session( SessionState::Normal )
{
	setAttribute( Qt::WA_DeleteOnClose );

	auto main_widget = new QWidget(this);
	auto vbox = new QVBoxLayout(main_widget);
	vbox->setSpacing( 0 );
	vbox->setContentsMargins(0, 0, 0, 0);

	auto w = new QWidget(main_widget);
	auto hbox = new QHBoxLayout(w);
	hbox->setSpacing( 0 );
	hbox->setContentsMargins(0, 0, 0, 0);
	m_workspaceLayout = hbox;

	auto sideBar = new SideBar(Qt::Vertical, w);
	m_sideBar = sideBar;

	auto splitter = new QSplitter(Qt::Horizontal, w);
	splitter->setChildrenCollapsible( false );
	m_workspaceSplitter = splitter;

	ConfigManager* confMgr = ConfigManager::inst();
	bool sideBarOnRight = confMgr->value("ui", "sidebaronright").toInt();

	emit initProgress(tr("Preparing plugin browser"));
	sideBar->appendTab( new PluginBrowser( splitter ) );
	emit initProgress(tr("Preparing file browsers"));

	sideBar->appendTab(new FileBrowser(FileBrowser::Type::Favorites, ConfigManager::inst()->favoriteItems().join("*"), FileItem::defaultFilters(), "My Favorites",
		embed::getIconPixmap("star").transformed(QTransform().rotate(90)), splitter, false, "", ""));

	sideBar->appendTab(new FileBrowser(FileBrowser::Type::Normal,
		confMgr->userProjectsDir() + "*" + confMgr->factoryProjectsDir(), "*.mmp *.mmpz *.xml *.mid *.mpt",
		tr("My Projects"), embed::getIconPixmap("project_file").transformed(QTransform().rotate(90)), splitter, false,
		confMgr->userProjectsDir(), confMgr->factoryProjectsDir()));

	sideBar->appendTab(new FileBrowser(FileBrowser::Type::Normal,
		confMgr->userSamplesDir() + "*" + confMgr->factorySamplesDir(), FileItem::defaultFilters(), tr("My Samples"),
		embed::getIconPixmap("sample_file").transformed(QTransform().rotate(90)), splitter, false,
		confMgr->userSamplesDir(), confMgr->factorySamplesDir()));

	sideBar->appendTab(new FileBrowser(FileBrowser::Type::Normal,
		confMgr->userPresetsDir() + "*" + confMgr->factoryPresetsDir(), "*.xpf *.cs.xml *.xiz *.lv2", tr("My Presets"),
		embed::getIconPixmap("preset_file").transformed(QTransform().rotate(90)), splitter, false,
		confMgr->userPresetsDir(), confMgr->factoryPresetsDir()));

	sideBar->appendTab(new FileBrowser(FileBrowser::Type::Normal, QDir::homePath(), FileItem::defaultFilters(),
		tr("My Home"), embed::getIconPixmap("home").transformed(QTransform().rotate(90)), splitter, false));

	QStringList root_paths;
	QString title = tr("Root Directory");
	bool dirs_as_items = false;

#ifdef LMMS_BUILD_APPLE
	title = tr( "Volumes" );
	root_paths += "/Volumes";
#elif defined(LMMS_BUILD_WIN32)
	title = tr( "My Computer" );
	dirs_as_items = true;
#endif

#if ! defined(LMMS_BUILD_APPLE)
	QFileInfoList drives = QDir::drives();
	for( const QFileInfo & drive : drives )
	{
		root_paths += drive.absolutePath();
	}
#endif

	sideBar->appendTab(new FileBrowser(FileBrowser::Type::Normal, root_paths.join("*"), FileItem::defaultFilters(), title,
		embed::getIconPixmap("computer").transformed(QTransform().rotate(90)), splitter, dirs_as_items));

	m_workspace = new MovableQMdiArea(splitter);

	// Load background (scaled to fill; reapplied on viewport resize)
	emit initProgress(tr("Loading background picture"));
	m_workspace->viewport()->installEventFilter( this );
	applyWorkspaceBackground();

	m_workspace->setOption( QMdiArea::DontMaximizeSubWindowOnActivation );
	m_workspace->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	m_workspace->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

	// Workspace mode: tabbed (one editor at a time, drag tabs out to
	// detach) is the default for new configs; classic floating
	// sub-windows remain available via View > Sub-window layout.
	if( ConfigManager::inst()->value("ui", "workspacemode", "tabbed") != "subwindow" )
	{
		setTabbedLayout( true );
	}

	hbox->addWidget(sideBar);
	hbox->addWidget(splitter);
	// If the user wants the sidebar on the right, we move the workspace and
	// the splitter to the "left" side, or the first widgets in their list
	if (sideBarOnRight)
	{
		splitter->insertWidget(0, m_workspace);
		hbox->insertWidget(0, splitter);
	}

	if( !confMgr->value( "ui", "sidebarvisible", "1" ).toInt() )
	{
		sideBar->hide();
	}

	// create global-toolbar at the top of our window
	m_toolBar = new QWidget( main_widget );
	m_toolBar->setObjectName( "mainToolbar" );
	m_toolBar->setFixedHeight( 64 );
	m_toolBar->move( 0, 0 );

	// add layout for organizing quite complex toolbar-layouting
	m_toolBarLayout = new QGridLayout( m_toolBar/*, 2, 1*/ );
	m_toolBarLayout->setContentsMargins(0, 0, 0, 0);
	m_toolBarLayout->setSpacing( 0 );

	vbox->addWidget( m_toolBar );
	vbox->addWidget( w );
	setCentralWidget( main_widget );

	m_updateTimer.start( 1000 / 60, this );  // 60 fps

	if( ConfigManager::inst()->value( "ui", "enableautosave" ).toInt() )
	{
		// connect auto save
		connect(&m_autoSaveTimer, SIGNAL(timeout()), this, SLOT(autoSave()));
		m_autoSaveInterval = ConfigManager::inst()->value(
					"ui", "saveinterval" ).toInt() < 1 ?
						DEFAULT_AUTO_SAVE_INTERVAL :
				ConfigManager::inst()->value(
					"ui", "saveinterval" ).toInt();

		// The auto save function mustn't run until there is a project
		// to save or it will run over recover.mmp if you hesitate at the
		// recover messagebox for a minute. It is now started in main.
		// See autoSaveTimerReset() in MainWindow.h
	}

	connect( Engine::getSong(), SIGNAL(playbackStateChanged()),
				this, SLOT(updatePlayPauseIcons()));

	connect(Engine::getSong(), SIGNAL(modified()), SLOT(onSongModified()));
	connect(Engine::getSong(), SIGNAL(projectFileNameChanged()), SLOT(onProjectFileNameChanged()));

	maximized = isMaximized();
	new QShortcut(QKeySequence(Qt::Key_F11), this, SLOT(toggleFullscreen()));

	if (ConfigManager::inst()->value("tooltips", "disabled").toInt())
	{
		qApp->installEventFilter(this);
	}

	installEventFilter(this);
}




MainWindow::~MainWindow()
{
	for( PluginView *view : m_tools )
	{
		delete view->model();
		delete view;
	}
	// TODO: Close tools
	// Stop every descendant timer before Engine::destroy()
	// below: widgets destroyed later by the base-class
	// teardown (mixer, toolbar meters, ...) must not fire
	// timer callbacks into the already-freed engine
	// (shutdown SIGSEGV in MixerChannelView loudness timer).
	for( auto * timer : findChildren<QTimer *>() )
	{
		timer->stop();
	}
	// dependencies are such that the editors must be destroyed BEFORE Song is deletect in Engine::destroy
	//   see issue #2015 on github
	// The CAVA widget is reparented to this window's toolbar,
	// so deleting the song editor does not destroy it; without
	// this it would be destroyed by the base-class
	// deleteChildren AFTER Engine::destroy() below, calling
	// into the freed AudioEngine (shutdown SIGSEGV).
	if( auto * se = getGUI()->songEditor() )
	{
		delete se->m_editor->cavaWidget();
	}
	delete getGUI()->automationEditor();
	delete getGUI()->pianoRoll();
	delete getGUI()->songEditor();
	// destroy engine which will do further cleanups etc.
	Engine::destroy();
}




void MainWindow::finalize()
{
	resetWindowTitle();
	setWindowIcon( embed::getIconPixmap( "icon_small" ) );

	auto addAction = [this](QMenu* menu, std::string_view icon, const QString& text,
		const QKeySequence& shortcut, auto(MainWindow::* slot)()) -> QAction*
	{
#if (QT_VERSION >= QT_VERSION_CHECK(6, 3, 0))
		return menu->addAction(embed::getIconPixmap(icon), text, shortcut, this, slot);
#else
		return menu->addAction(embed::getIconPixmap(icon), text, this, slot, shortcut);
#endif
	};

	// project-popup-menu
	auto project_menu = new QMenu(this);
	menuBar()->addMenu( project_menu )->setText( tr( "&File" ) );

	addAction(project_menu, "project_new", tr("&New"),
		QKeySequence::New, &MainWindow::createNewProject);

	auto templates_menu = new TemplatesMenu( this );
	project_menu->addMenu(templates_menu);

	addAction(project_menu, "project_open", tr("&Open..."),
		QKeySequence::Open, &MainWindow::openProject);

	project_menu->addMenu(new RecentProjectsMenu(this));

	addAction(project_menu, "project_save", tr("&Save"),
		QKeySequence::Save, &MainWindow::saveProject);

	addAction(project_menu, "project_save", tr("Save &As..."),
		keySequence(Qt::CTRL, Qt::SHIFT, Qt::Key_S), &MainWindow::saveProjectAs);

	addAction(project_menu, "project_save", tr("Save as New &Version"),
		keySequence(Qt::CTRL, Qt::ALT, Qt::Key_S), &MainWindow::saveProjectAsNewVersion);

	project_menu->addAction(embed::getIconPixmap("project_save"), tr("Save as default template"),
		this, &MainWindow::saveProjectAsDefaultTemplate);

	project_menu->addAction(tr("Remove &missing plugins…"),
		this, &MainWindow::removeMissingPlugins);

	project_menu->addSeparator();

	project_menu->addAction(embed::getIconPixmap("project_import"), tr("Import..."),
		this, &MainWindow::onImportProject);

	addAction(project_menu, "project_export", tr("E&xport..."),
		keySequence(Qt::CTRL, Qt::Key_E), &MainWindow::onExportProject);

	addAction(project_menu, "project_export", tr("Export &Tracks..."),
		keySequence(Qt::CTRL, Qt::SHIFT, Qt::Key_E), &MainWindow::onExportProjectTracks);

	addAction(project_menu, "midi_file", tr("Export &MIDI..."),
		keySequence(Qt::CTRL, Qt::Key_M), &MainWindow::onExportProjectMidi);

	project_menu->addSeparator();

	project_menu->addAction(embed::getIconPixmap("exit"), tr("&Quit"),
		qApp, SLOT(closeAllWindows()))->setShortcut(keySequence(Qt::CTRL, Qt::Key_Q));

	auto edit_menu = new QMenu(this);
	menuBar()->addMenu( edit_menu )->setText( tr( "&Edit" ) );

	m_undoAction = addAction(edit_menu, "edit_undo", tr("Undo"),
		QKeySequence::Undo, &MainWindow::undo);

	m_redoAction = addAction(edit_menu, "edit_redo", tr("Redo"),
		QKeySequence::Redo, &MainWindow::redo);

	m_undoAction->setShortcutContext(Qt::ApplicationShortcut);
	m_redoAction->setShortcutContext(Qt::ApplicationShortcut);

	edit_menu->addSeparator();
	edit_menu->addAction(embed::getIconPixmap("microtuner"), tr("Scales and keymaps"),
		this, SLOT(toggleMicrotunerWin()));
	edit_menu->addAction(embed::getIconPixmap("setup_general"), tr("Settings"),
		this, SLOT(showSettingsDialog()));

	connect(edit_menu, SIGNAL(aboutToShow()), this, SLOT(updateUndoRedoButtons()));

	m_viewMenu = new QMenu( this );
	menuBar()->addMenu( m_viewMenu )->setText( tr( "&View" ) );
	connect( m_viewMenu, SIGNAL(aboutToShow()),
		 this, SLOT(updateViewMenu()));
	connect( m_viewMenu, SIGNAL(triggered(QAction*)), this,
		SLOT(updateConfig(QAction*)));
	updateViewMenu();


	m_toolsMenu = new QMenu( this );
	for( const Plugin::Descriptor* desc : getPluginFactory()->descriptors(Plugin::Type::Tool) )
	{
		m_toolsMenu->addAction( desc->logo->pixmap(), desc->displayName );
		m_tools.push_back( ToolPlugin::instantiate( desc->name, /*this*/nullptr )
						   ->createView(this) );
	}
	if( !m_toolsMenu->isEmpty() )
	{
		menuBar()->addMenu( m_toolsMenu )->setText( tr( "&Tools" ) );
		connect( m_toolsMenu, SIGNAL(triggered(QAction*)),
					this, SLOT(showTool(QAction*)));
	}


	// help-popup-menu
	auto help_menu = new QMenu(this);
	menuBar()->addMenu( help_menu )->setText( tr( "&Help" ) );
	// May use offline help
	if( true )
	{
		help_menu->addAction( embed::getIconPixmap( "help" ),
						tr( "Online Help" ),
						this, SLOT(browseHelp()));
	}
	else
	{
		help_menu->addAction( embed::getIconPixmap( "help" ),
							tr( "Help" ),
							this, SLOT(help()));
	}

	help_menu->addSeparator();
	help_menu->addAction( embed::getIconPixmap( "icon_small" ), tr( "About" ),
				  this, SLOT(aboutLMMS()));

	// create tool-buttons
	auto project_new = new ToolButton(
		embed::getIconPixmap("project_new"), tr("Create new project"), this, SLOT(createNewProject()), m_toolBar);

	auto project_new_from_template = new ToolButton(embed::getIconPixmap("project_new_from_template"),
		tr("Create new project from template"), this, SLOT(emptySlot()), m_toolBar);
	project_new_from_template->setMenu( templates_menu );
	project_new_from_template->setPopupMode( ToolButton::InstantPopup );

	auto project_open = new ToolButton(
		embed::getIconPixmap("project_open"), tr("Open existing project"), this, SLOT(openProject()), m_toolBar);

	auto project_open_recent = new ToolButton(embed::getIconPixmap("project_open_recent"),
		tr("Recently opened projects"), this, SLOT(emptySlot()), m_toolBar);
	project_open_recent->setMenu( new RecentProjectsMenu(this) );
	project_open_recent->setPopupMode( ToolButton::InstantPopup );

	auto project_save = new ToolButton(
		embed::getIconPixmap("project_save"), tr("Save current project"), this, SLOT(saveProject()), m_toolBar);

	auto project_export = new ToolButton(
		embed::getIconPixmap("project_export"), tr("Export current project"), this, SLOT(onExportProject()), m_toolBar);

	m_metronomeToggle = new ToolButton(
				embed::getIconPixmap( "metronome" ),
				tr( "Metronome" ),
				this, SLOT(onToggleMetronome()),
							m_toolBar );
	m_metronomeToggle->setCheckable(true);
	m_metronomeToggle->setChecked(Engine::getSong()->metronome().active());

	m_toolBarLayout->setColumnMinimumWidth( 0, 5 );
	m_toolBarLayout->addWidget( project_new, 0, 1 );
	m_toolBarLayout->addWidget( project_new_from_template, 0, 2 );
	m_toolBarLayout->addWidget( project_open, 0, 3 );
	m_toolBarLayout->addWidget( project_open_recent, 0, 4 );
	m_toolBarLayout->addWidget( project_save, 0, 5 );
	m_toolBarLayout->addWidget( project_export, 0, 6 );
	m_toolBarLayout->addWidget( m_metronomeToggle, 0, 7 );


	// window-toolbar
	auto song_editor_window = new ToolButton(embed::getIconPixmap("songeditor"), tr("Song Editor") + " (Ctrl+1)", this,
		SLOT(toggleSongEditorWin()), m_toolBar);
	song_editor_window->setShortcut(keySequence(Qt::CTRL, Qt::Key_1));

	auto pattern_editor_window = new ToolButton(embed::getIconPixmap("pattern_track_btn"),
		tr("Pattern Editor") + " (Ctrl+2)", this, SLOT(togglePatternEditorWin()), m_toolBar);
	pattern_editor_window->setShortcut(keySequence(Qt::CTRL, Qt::Key_2));

	auto piano_roll_window = new ToolButton(
		embed::getIconPixmap("piano"), tr("Piano Roll") + " (Ctrl+3)", this, SLOT(togglePianoRollWin()), m_toolBar);
	piano_roll_window->setShortcut(keySequence(Qt::CTRL, Qt::Key_3));

	auto automation_editor_window = new ToolButton(embed::getIconPixmap("automation"),
		tr("Automation Editor") + " (Ctrl+4)", this, SLOT(toggleAutomationEditorWin()), m_toolBar);
	automation_editor_window->setShortcut(keySequence(Qt::CTRL, Qt::Key_4));

	auto mixer_window = new ToolButton(
		embed::getIconPixmap("mixer"), tr("Mixer") + " (Ctrl+5)", this, SLOT(toggleMixerWin()), m_toolBar);
	mixer_window->setShortcut(keySequence(Qt::CTRL, Qt::Key_5));

	auto controllers_window = new ToolButton(embed::getIconPixmap("controller"),
		tr("Show/hide controller rack") + " (Ctrl+6)", this, SLOT(toggleControllerRack()), m_toolBar);
	controllers_window->setShortcut(keySequence(Qt::CTRL, Qt::Key_6));

	auto project_notes_window = new ToolButton(embed::getIconPixmap("project_notes"),
		tr("Show/hide project notes") + " (Ctrl+7)", this, SLOT(toggleProjectNotesWin()), m_toolBar);
	project_notes_window->setShortcut(keySequence(Qt::CTRL, Qt::Key_7));

	m_toolBarLayout->addWidget( song_editor_window, 1, 1 );
	m_toolBarLayout->addWidget( pattern_editor_window, 1, 2 );
	m_toolBarLayout->addWidget( piano_roll_window, 1, 3 );
	m_toolBarLayout->addWidget( automation_editor_window, 1, 4 );
	m_toolBarLayout->addWidget( mixer_window, 1, 5 );
	m_toolBarLayout->addWidget( controllers_window, 1, 6 );
	m_toolBarLayout->addWidget( project_notes_window, 1, 7 );
	m_toolBarLayout->setColumnStretch( 100, 1 );

	// setup-dialog opened before?
	if( !ConfigManager::inst()->value( "app", "configured" ).toInt() )
	{
		ConfigManager::inst()->setValue( "app", "configured", "1" );
		// no, so show it that user can setup everything
		SetupDialog sd;
		sd.exec();
	}
	// look whether the audio engine failed to start the audio device selected by the
	// user and is using AudioDummy as a fallback
	// or the audio device is set to invalid one
	else if( Engine::audioEngine()->audioDevStartFailed() || !AudioEngine::isAudioDevNameValid(
		ConfigManager::inst()->value( "audioengine", "audiodev" ) ) )
	{
		QMessageBox::critical(nullptr, "Audio device setup failed",
			tr("Failed to setup audio device for playback. Try adjusting your audio device settings (e.g. the sample rate), then restart 3MS."));

		// if so, offer the audio settings section of the setup dialog
		SetupDialog sd( SetupDialog::ConfigTab::AudioSettings );
		sd.exec();
	}

	// Add editor subwindows
	addWindowedWidget(getGUI()->automationEditor());
	addWindowedWidget(getGUI()->patternEditor());
	addWindowedWidget(getGUI()->pianoRoll());
	addWindowedWidget(getGUI()->songEditor());

	getGUI()->automationEditor()->parentWidget()->hide();
	getGUI()->patternEditor()->parentWidget()->move(610, 5);
	getGUI()->patternEditor()->parentWidget()->hide();
	getGUI()->pianoRoll()->parentWidget()->move(5, 5);
	getGUI()->pianoRoll()->parentWidget()->hide();
	getGUI()->songEditor()->parentWidget()->move(5, 5);
	getGUI()->songEditor()->parentWidget()->show();

	// reset window title every time we change the state of a subwindow to show the correct title
	for( const QMdiSubWindow * subWindow : workspace()->subWindowList() )
	{
		connect( subWindow, SIGNAL(windowStateChanged(Qt::WindowStates,Qt::WindowStates)), this, SLOT(resetWindowTitle()));
	}
}


int MainWindow::addWidgetToToolBar( QWidget * _w, int _row, int _col )
{
	int col = ( _col == -1 ) ? m_toolBarLayout->columnCount() + 7 : _col;
	if( _w->height() > 32 || _row == -1 )
	{
		m_toolBarLayout->addWidget( _w, 0, col, 2, 1 );
	}
	else
	{
		m_toolBarLayout->addWidget( _w, _row, col );
	}
	return( col );
}




void MainWindow::addSpacingToToolBar( int _size )
{
	m_toolBarLayout->setColumnMinimumWidth( m_toolBarLayout->columnCount() +
								7, _size );
}



void MainWindow::addToolBarSeparator()
{
	auto * separator = new QFrame( m_toolBar );
	separator->setObjectName( QStringLiteral( "toolbarSeparator" ) );
	separator->setFrameShape( QFrame::VLine );
	// Width matches QToolBar::separator in the theme so the main
	// toolbar separators look exactly like the editor ones.
	separator->setFixedWidth( 13 );
	const int col = m_toolBarLayout->columnCount() + 7;
	m_toolBarLayout->addWidget( separator, 0, col, 2, 1 );
}



void MainWindow::setSideBarVisible( bool visible )
{
	if( !m_sideBar )
	{
		return;
	}

	m_sideBar->setVisible( visible );
	if( !visible )
	{
		m_sideBar->hideAllWidgets();
	}

	ConfigManager::inst()->setValue( "ui", "sidebarvisible",
		QString::number( visible ) );
}



void MainWindow::setSideBarOnRight( bool onRight )
{
	if( !m_sideBar || !m_workspaceSplitter || !m_workspaceLayout )
	{
		return;
	}

	m_workspaceLayout->removeWidget( m_sideBar );
	m_workspaceLayout->removeWidget( m_workspaceSplitter );
	if( onRight )
	{
		m_workspaceLayout->addWidget( m_workspaceSplitter );
		m_workspaceLayout->addWidget( m_sideBar );
	}
	else
	{
		m_workspaceLayout->addWidget( m_sideBar );
		m_workspaceLayout->addWidget( m_workspaceSplitter );
	}

	// Also move the workspace inside the splitter so open browser
	// panels sit next to the strip: first when the sidebar is on
	// the right, last (after the panels) when it is on the left.
	QList<QWidget *> panels;
	for( int i = 0; i < m_workspaceSplitter->count(); ++i )
	{
		if( auto * w = m_workspaceSplitter->widget( i ) )
		{
			if( w != m_workspace )
			{
				panels.append( w );
			}
		}
	}
	if( onRight )
	{
		m_workspaceSplitter->insertWidget( 0, m_workspace );
		for( int i = 0; i < panels.size(); ++i )
		{
			m_workspaceSplitter->insertWidget( i + 1, panels.at( i ) );
		}
	}
	else
	{
		for( int i = 0; i < panels.size(); ++i )
		{
			m_workspaceSplitter->insertWidget( i, panels.at( i ) );
		}
		m_workspaceSplitter->insertWidget( panels.size(), m_workspace );
	}

	ConfigManager::inst()->setValue( "ui", "sidebaronright",
		QString::number( onRight ) );
}




SubWindow* MainWindow::addWindowedWidget(QWidget *w, Qt::WindowFlags windowFlags)
{
	// wrap the widget in our own *custom* window that patches some errors in QMdiSubWindow
	auto win = new SubWindow(m_workspace->viewport(), windowFlags);
	connect(this, &MainWindow::detachAllSubWindows, win, &SubWindow::setDetached);
	win->setWidget(w);

	if (w)
	{
		// TODO: somehow make this work on any setWidget
		connect(w, &QWidget::destroyed, win, &SubWindow::deleteLater);

		if (w->sizeHint().isValid())
		{
			auto titleBarHeight = win->titleBarHeight();
			auto frameWidth = win->frameWidth();
			QSize delta(2* frameWidth, titleBarHeight + frameWidth);
			win->resize(delta + w->sizeHint());
		}
	}

	m_workspace->addSubWindow(win);

	if( m_workspace->viewMode() == QMdiArea::TabbedView )
	{
		liftSubWindowConstraints( win );
	}

	applyBackgroundTransparency( w );

	return win;
}



void MainWindow::setAllSubWindowsDetached(bool detached)
{
	emit detachAllSubWindows(detached);
}




void MainWindow::tileWindows()
{
	m_workspace->tileSubWindows();
}




void MainWindow::cascadeWindows()
{
	m_workspace->cascadeSubWindows();
}




void MainWindow::liftSubWindowConstraints( QMdiSubWindow * sub )
{
	if( !sub || !sub->widget() )
	{
		return;
	}

	auto * content = sub->widget();

	// Save the original cap/policy once. If a later lift happens
	// after the widget capped itself in its constructor (it saved
	// "unlimited" at add time), refresh the saved original so
	// leaving tabbed mode restores the real cap.
	if( !m_savedMaxSizes.contains( content )
		|| ( m_savedMaxSizes[content].width() == QWIDGETSIZE_MAX
			&& content->maximumSize().width() != QWIDGETSIZE_MAX ) )
	{
		m_savedMaxSizes[content] = content->maximumSize();
		m_savedSizePolicies[content] = content->sizePolicy();
	}

	content->setMaximumSize( QWIDGETSIZE_MAX, QWIDGETSIZE_MAX );
	// Some utility views pin themselves Fixed (e.g. TapTempoView's
	// pad); let them fill the page.
	content->setSizePolicy( QSizePolicy::Expanding, QSizePolicy::Expanding );
}



void MainWindow::syncTabOrder()
{
	const auto subs = m_workspace->subWindowList();

	m_tabOrder.erase(
		std::remove_if( m_tabOrder.begin(), m_tabOrder.end(),
			[&subs]( QMdiSubWindow * sub ) { return !subs.contains( sub ); } ),
		m_tabOrder.end() );

	for( auto * sub : subs )
	{
		if( !m_tabOrder.contains( sub ) )
		{
			m_tabOrder.append( sub );
		}
	}

	if( m_tabOrder.size() != subs.size() )
	{
		m_tabOrder = subs;
	}
}



void MainWindow::scheduleHideOtherSubWindows( QMdiSubWindow * keep )
{
	const int generation = ++m_hideOthersGeneration;
	QTimer::singleShot( 0, this, [this, keep, generation]() {
		if( generation == m_hideOthersGeneration )
		{
			hideOtherSubWindows( keep );
		}
	} );
}



void MainWindow::hideOtherSubWindows( QMdiSubWindow * keep )
{
	for( auto * genericWin : m_workspace->subWindowList() )
	{
		auto * win = qobject_cast<SubWindow *>( genericWin );
		if( win && win != keep && !win->isDetached() )
		{
			win->hide();
		}
	}

	// An earlier deferred pass (or Qt's tabbed stacking during the
	// startup currentChanged storm) may have hidden the keep page;
	// explicitly re-show it so the workspace never ends up blank.
	if( keep )
	{
		keep->show();
		if( m_workspace->viewMode() == QMdiArea::TabbedView )
		{
			keep->showMaximized();
		}
	}

	// Qt disables tabs of hidden subwindows; re-enable them all so
	// every editor stays reachable by clicking its tab (our tab-bar
	// handler re-shows the clicked page).
	if( auto * tabBar = m_workspace->findChild<QTabBar *>() )
	{
		for( int i = 0; i < tabBar->count(); ++i )
		{
			tabBar->setTabEnabled( i, true );
		}
	}

	// Force a relayout/repaint of the kept page: on first activation
	// after startup it can otherwise come up blank/small until the
	// next tab switch (whichever tab is loaded first).
	if( keep && keep->widget() )
	{
		auto * content = keep->widget();
		if( qEnvironmentVariableIsSet( "LMMS_DEBUG_SUBWINDOW" ) )
		{
			auto * dbgTabBar = m_workspace->findChild<QTabBar *>();
			qWarning() << "hideOthers keep:" << content->metaObject()->className()
				<< "subGeom=" << keep->geometry() << "subVisible=" << keep->isVisible()
				<< "widgetGeom=" << content->geometry() << "widgetVisible=" << content->isVisible()
				<< "workspaceGeom=" << m_workspace->geometry() << "viewMode=" << m_workspace->viewMode()
				<< "tabCurrent=" << ( dbgTabBar ? dbgTabBar->currentIndex() : -1 )
				<< "active=" << ( m_workspace->activeSubWindow() && m_workspace->activeSubWindow()->widget()
					? m_workspace->activeSubWindow()->widget()->metaObject()->className() : "none" );
		}
		content->updateGeometry();
		if( auto * layout = content->layout() )
		{
			layout->activate();
		}
		content->update();
		keep->update();
	}
}




void MainWindow::applyWorkspaceBackground()
{
	const QString path = ConfigManager::inst()->backgroundPicFile();
	if( path != m_backgroundPath )
	{
		m_backgroundPath = path;
		m_backgroundImage = path.isEmpty() ? QImage() : QImage( path );
		// Invalidate the cover-scaled pixmap: with an unchanged
		// workspace size the rebuild check below would otherwise
		// reuse the previous image when swapping files live.
		m_lastCoverSize = QSize();
	}

	if( m_backgroundImage.isNull() )
	{
		m_workspace->setBackground( Qt::NoBrush );

		if( m_bgTransparencyApplied )
		{
			// Restore editor/widget palettes saved on apply
			for( auto it = m_savedWindowBrushes.begin();
				it != m_savedWindowBrushes.end(); ++it )
			{
				if( it.key() )
				{
					QPalette pal = it.key()->palette();
					pal.setBrush( QPalette::Window, it.value().windowBrush );
					it.key()->setPalette( pal );
					it.key()->setAutoFillBackground( it.value().autoFill );
				}
			}
			m_savedWindowBrushes.clear();
			m_bgTransparencyApplied = false;
			m_lastCoverSize = QSize();

			for( auto * sub : m_workspace->subWindowList() )
			{
				if( sub->widget() )
				{
					if( auto * tcv = sub->widget()->findChild<TrackContainerView *>() )
					{
						tcv->contentWidget()->setStyleSheet( QString() );
						tcv->contentWidget()->viewport()->setStyleSheet( QString() );
					}
				}
			}
		}
		m_backgroundPixmap = QPixmap();
		refreshSubWindowBackgrounds();
		return;
	}

	// The one background image, cover-scaled to the workspace.
	// Editors paint dimmed layers (semi-transparent fills) over
	// it; nothing else needs the pixmap itself.
	const QSize viewSize = m_workspace->viewport()->size();
	if( viewSize != m_lastCoverSize || m_backgroundPixmap.isNull() )
	{
		m_lastCoverSize = viewSize;
		QPixmap pixmap = QPixmap::fromImage( m_backgroundImage );
		if( viewSize.isValid() && !viewSize.isEmpty() )
		{
			pixmap = pixmap.scaled( viewSize, Qt::KeepAspectRatioByExpanding,
				Qt::SmoothTransformation );
			const int x = ( pixmap.width() - viewSize.width() ) / 2;
			const int y = ( pixmap.height() - viewSize.height() ) / 2;
			pixmap = pixmap.copy( x, y, viewSize.width(), viewSize.height() );
		}
		m_backgroundPixmap = pixmap;
	}
	m_workspace->setBackground( QBrush( m_backgroundPixmap ) );

	if( !m_bgTransparencyApplied )
	{
		m_bgTransparencyApplied = true;
		for( auto * sub : m_workspace->subWindowList() )
		{
			if( sub->widget() )
			{
				applyBackgroundTransparency( sub->widget() );
			}
		}
		refreshSubWindowBackgrounds();
	}
}



void MainWindow::applyCavaSettings()
{
	auto * se = getGUI() ? getGUI()->songEditor() : nullptr;
	auto * cava = se && se->m_editor ? se->m_editor->cavaWidget() : nullptr;
	if( !cava )
	{
		return;
	}
	const bool enabled = CavaVisualizerWidget::cavaAvailable()
		&& ConfigManager::inst()->value( "ui", "cavaenabled", "1" ).toInt();
	cava->setVisible( enabled );
	if( enabled )
	{
		cava->restartProcess();
	}
}



void MainWindow::applyBackgroundTransparency( QWidget * widget )
{
	if( !widget || m_backgroundPixmap.isNull() )
	{
		return;
	}

	auto setTransparent = [this]( QWidget * w ) {
		if( !m_savedWindowBrushes.contains( w ) )
		{
			m_savedWindowBrushes[w] = {
				w->palette().brush( QPalette::Window ),
				w->autoFillBackground() };
		}
		QPalette pal = w->palette();
		pal.setBrush( QPalette::Window, QBrush( Qt::NoBrush ) );
		w->setPalette( pal );
		w->setAutoFillBackground( false );
	};

	setTransparent( widget );

	// Track container + scroll area/viewport form the empty
	// canvas surfaces inside editor windows; make them
	// transparent too (their painted layers are dimmed fills).
	if( auto * tcv = widget->findChild<TrackContainerView *>() )
	{
		setTransparent( tcv );
		auto * scrollArea = tcv->contentWidget();
		setTransparent( scrollArea );
		// The theme paints QFrame descendants of the container
		// opaque; widget stylesheets win over those rules.
		scrollArea->setStyleSheet(
			QStringLiteral( "background: transparent;" ) );
		auto * viewport = scrollArea->viewport();
		viewport->setStyleSheet(
			QStringLiteral( "background: transparent;" ) );
		setTransparent( viewport );
	}
}



void MainWindow::refreshSubWindowBackgrounds()
{
	for( auto * sub : m_workspace->subWindowList() )
	{
		if( sub->widget() )
		{
			if( auto * tcv = sub->widget()->findChild<TrackContainerView *>() )
			{
				tcv->refreshTrackBackgrounds();
			}
			// Canvases read their layer alpha live from config
			sub->widget()->update();
		}
	}
}



void MainWindow::connectWorkspaceTabBar()
{
	// Find by type, not object name: Qt 6.10's internal tab bar is not
	// named "qt_tabwidget_tabbar" (looking it up by that name silently
	// failed, leaving tab clicks unwired - the original bug).
	auto * tabBar = m_workspace->findChild<QTabBar *>();
	if( !tabBar )
	{
		// QMdiArea creates its tab bar lazily; retry a bounded number
		// of times after this event-loop turn.
		if( ++m_tabBarConnectRetries < 50 )
		{
			QTimer::singleShot( 0, this, [this]() { connectWorkspaceTabBar(); } );
		}
		return;
	}
	m_tabBarConnectRetries = 0;

	// QMdiArea's own currentChanged -> activation wiring does not fire
	// reliably with our custom SubWindow subclass (tab clicks switch
	// the tab bar's highlight but the page never activates), so drive
	// activation explicitly: show + maximize the subwindow for the
	// clicked tab, then hide the others one event-loop turn later
	// (Qt's deactivation path re-shows the previous page floating via
	// showNormal after our slot would run synchronously; deferring
	// guarantees we have the last word). Safe to call repeatedly.
	// Tabs can be dragged to reorder; track the order ourselves
	// (syncTabOrder reconciles additions/removals) because the
	// tab index must map to the subwindow at that tab position.
	tabBar->setMovable( true );
	disconnect( tabBar, &QTabBar::tabMoved, this, nullptr );
	connect( tabBar, &QTabBar::tabMoved, this,
		[this]( int from, int to ) {
			syncTabOrder();
			if( from >= 0 && from < m_tabOrder.size()
				&& to >= 0 && to < m_tabOrder.size() )
			{
				m_tabOrder.move( from, to );
			}
		} );

	disconnect( tabBar, &QTabBar::currentChanged, this, nullptr );
	connect( tabBar, &QTabBar::currentChanged, this,
		[this]( int index ) {
			syncTabOrder();
			if( index < 0 || index >= m_tabOrder.size() )
			{
				return;
			}
			auto * sub = m_tabOrder.at( index );
			if( m_workspace->viewMode() == QMdiArea::TabbedView )
			{
				// Lift caps at activation time: this is the first
				// moment after every constructor has run, and it
				// covers pages added after startup too.
				liftSubWindowConstraints( sub );
			}
			sub->show();
			m_workspace->setActiveSubWindow( sub );
			if( m_workspace->viewMode() == QMdiArea::TabbedView )
			{
				sub->showMaximized();
				scheduleHideOtherSubWindows( sub );
			}
		} );
}




void MainWindow::setTabbedLayout( bool tabbed )
{
	const bool wasTabbed = m_workspace->viewMode() == QMdiArea::TabbedView;

	// Snapshot the outgoing layout's open-window set before
	// switching: tabbed = tabs currently in the tray (area
	// members, in tab order); sub-window = windows currently
	// visible. Each layout then restores its own set on entry,
	// independent of what was opened/closed in the other layout.
	if( wasTabbed && !tabbed )
	{
		syncTabOrder();
		m_tabbedOpenSet = m_tabOrder;
	}
	else if( !wasTabbed && tabbed && !m_workspace->subWindowList().isEmpty() )
	{
		m_subwindowOpenSet.clear();
		for( auto * sub : m_workspace->subWindowList() )
		{
			if( sub->isVisible() )
			{
				m_subwindowOpenSet.append( sub );
			}
		}
	}

	m_workspace->setViewMode( tabbed
		? QMdiArea::TabbedView : QMdiArea::SubWindowView );
	m_workspace->setTabsClosable( tabbed );
	// In tabbed mode the active subwindow must fill the workspace
	// (DontMaximizeSubWindowOnActivation would leave it at its saved
	// floating size); in sub-window mode keep the original behavior.
	m_workspace->setOption( QMdiArea::DontMaximizeSubWindowOnActivation, !tabbed );

	if( tabbed )
	{
		// Qt disables the tabs of hidden subwindows in tabbed mode, so
		// editors hidden in sub-window mode (or by saved visibility)
		// would have dead tabs. Show this layout's saved set (all
		// editors on first entry; the area only displays the active
		// page), take everything else out of the tray, then restore
		// the previously active one.
		// Also lift maximum-size caps (e.g. MicrotunerConfig's
		// 500x700) so pages can actually fill the workspace; the
		// originals are restored when leaving tabbed mode.
		auto * previouslyActive = m_workspace->activeSubWindow();
		const bool haveSavedSet = !m_tabbedOpenSet.isEmpty();
		for( auto * genericWin : m_workspace->subWindowList() )
		{
			if( auto * win = qobject_cast<SubWindow *>( genericWin ) )
			{
				if( win->isDetached() )
				{
					continue;
				}
				if( haveSavedSet && !m_tabbedOpenSet.contains( win ) )
				{
					m_workspace->removeSubWindow( win );
					if( win->widget() )
					{
						win->widget()->hide();
					}
					win->hide();
					continue;
				}
				liftSubWindowConstraints( win );
				win->show();
			}
		}
		if( haveSavedSet )
		{
			// Re-add saved members currently outside the area
			for( auto * win : m_tabbedOpenSet )
			{
				if( win && !win->mdiArea() && !qobject_cast<SubWindow *>( win )->isDetached() )
				{
					liftSubWindowConstraints( win );
					m_workspace->addSubWindow( win );
					win->hide();
				}
			}
		}
		syncTabOrder();
		if( previouslyActive && m_workspace->subWindowList().contains( previouslyActive ) )
		{
			m_workspace->setActiveSubWindow( previouslyActive );
		}
		else if( auto * first = m_workspace->activeSubWindow() )
		{
			m_workspace->setActiveSubWindow( first );
		}
	}
	else
	{
		for( auto it = m_savedMaxSizes.begin(); it != m_savedMaxSizes.end(); ++it )
		{
			it.key()->setMaximumSize( it.value() );
		}
		m_savedMaxSizes.clear();
		for( auto it = m_savedSizePolicies.begin(); it != m_savedSizePolicies.end(); ++it )
		{
			it.key()->setSizePolicy( it.value() );
		}
		m_savedSizePolicies.clear();

		// Restore this layout's own visible set (re-adding
		// windows removed from the area by a tab X while tabbed)
		if( !m_subwindowOpenSet.isEmpty() )
		{
			for( auto * genericWin : m_workspace->subWindowList() )
			{
				if( auto * win = qobject_cast<SubWindow *>( genericWin ) )
				{
					if( win->isDetached() )
					{
						continue;
					}
					if( m_subwindowOpenSet.contains( win ) )
					{
						win->show();
						if( win->widget() )
						{
							win->widget()->show();
						}
					}
					else
					{
						win->hide();
					}
				}
			}
			for( auto * win : m_subwindowOpenSet )
			{
				if( win && !win->mdiArea() && !qobject_cast<SubWindow *>( win )->isDetached() )
				{
					m_workspace->addSubWindow( win );
					win->show();
					if( win->widget() )
					{
						win->widget()->show();
					}
				}
			}
		}
	}

	ConfigManager::inst()->setValue( "ui", "workspacemode",
		tabbed ? "tabbed" : "subwindow" );

	if( m_tabbedLayoutAction )
	{
		m_tabbedLayoutAction->setChecked( tabbed );
	}
	if( m_subwindowLayoutAction )
	{
		m_subwindowLayoutAction->setChecked( !tabbed );
	}

	// SubWindow titlebars/margins depend on the view mode
	for( auto * genericWin : m_workspace->subWindowList() )
	{
		if( auto * win = qobject_cast<SubWindow *>( genericWin ) )
		{
			win->updateTitleBar();
			win->update();
		}
	}

	connectWorkspaceTabBar();
}




void MainWindow::resetWindowLayout()
{
	// Via the editor widget's parent so this also finds the
	// Song Editor after its tab was closed (removed from area)
	auto * songEditorWin = qobject_cast<SubWindow *>(
		getGUI()->songEditor()->parentWidget() );

	if( !songEditorWin )
	{
		return;
	}

	if( m_workspace->viewMode() == QMdiArea::TabbedView )
	{
		// Tidy start: only the Song Editor tab initially; other
		// editors join the tray when first opened (their
		// subwindows reattach on show).
		removeAllSubWindowsExcept( songEditorWin );
		liftSubWindowConstraints( songEditorWin );
		if( !songEditorWin->mdiArea() )
		{
			m_workspace->addSubWindow( songEditorWin );
		}
		songEditorWin->show();
		songEditorWin->showMaximized();
		m_workspace->setActiveSubWindow( songEditorWin );

		// Hide the rest one turn later (after Qt's own activation
		// shuffling settles); tabs are re-enabled by the helper.
		scheduleHideOtherSubWindows( songEditorWin );
		return;
	}

	// Sub-window mode: activate/maximize the Song Editor first
	// (activation can trigger other editors to re-show themselves,
	// e.g. the Piano Roll opens for the selected pattern, possibly
	// via queued signals), so hide everything else one event-loop
	// turn later, after those queued re-shows have been delivered.
	songEditorWin->showMaximized();
	m_workspace->setActiveSubWindow( songEditorWin );

	QTimer::singleShot( 0, this, [this, songEditorWin]() {
		for( auto * genericWin : m_workspace->subWindowList() )
		{
			auto * win = qobject_cast<SubWindow *>( genericWin );
			if( win && win != songEditorWin )
			{
				win->hide();
			}
		}
	} );
}


void MainWindow::removeAllSubWindowsExcept( QMdiSubWindow * keep )
{
	for( auto * genericWin : m_workspace->subWindowList() )
	{
		auto * win = qobject_cast<SubWindow *>( genericWin );
		if( !win || win == keep || win->isDetached() )
		{
			continue;
		}
		m_workspace->removeSubWindow( win );
		if( win->widget() )
		{
			win->widget()->hide();
		}
		win->hide();
	}
	syncTabOrder();
}



void MainWindow::settleActiveTabbedSubWindow()
{
	if( m_workspace->viewMode() != QMdiArea::TabbedView )
	{
		return;
	}

	// Startup in tabbed mode: only the Song-Editor tab initially;
	// other editors join the tray when first opened.
	auto * songEditorWin = qobject_cast<SubWindow *>(
		getGUI()->songEditor()->parentWidget() );
	if( !songEditorWin || songEditorWin->isDetached() )
	{
		return;
	}

	removeAllSubWindowsExcept( songEditorWin );

	// Same activation sequence as a tab click (see
	// connectWorkspaceTabBar): session restore alone can leave the
	// first-shown page blank/capped until the user switches tabs.
	liftSubWindowConstraints( songEditorWin );
	if( !songEditorWin->mdiArea() )
	{
		m_workspace->addSubWindow( songEditorWin );
	}
	songEditorWin->show();
	m_workspace->setActiveSubWindow( songEditorWin );
	songEditorWin->showMaximized();

	scheduleHideOtherSubWindows( songEditorWin );
}



void MainWindow::resetWindowTitle()
{
	QString title(tr( "Untitled" ));

	if( Engine::getSong()->projectFileName() != "" )
	{
		title = QFileInfo( Engine::getSong()->projectFileName()
							).completeBaseName();
	}

	if( Engine::getSong()->isModified() )
	{
		title += '*';
	}

	if( getSession() == SessionState::Recover )
	{
		title += " - " + tr( "Recover session. Please save your work!" );
	}

	setWindowTitle( title + " - " + tr( "3MS %1" ).arg( LMMS_VERSION ) );
}




bool MainWindow::mayChangeProject(bool stopPlayback)
{
	if( stopPlayback )
	{
		Engine::getSong()->stop();
	}

	if( !Engine::getSong()->isModified() && getSession() != SessionState::Recover )
	{
		return( true );
	}

	// Separate message strings for modified and recovered files
	QString messageTitleRecovered = tr( "Recovered project not saved" );
	QString messageRecovered = tr( "This project was recovered from the "
					"previous session. It is currently "
					"unsaved and will be lost if you don't "
					"save it. Do you want to save it now?" );

	QString messageTitleUnsaved = tr( "Project not saved" );
	QString messageUnsaved = tr( "The current project was modified since "
					"last saving. Do you want to save it "
								"now?" );

	const auto& title = getSession() == SessionState::Recover
		? messageTitleRecovered
		: messageTitleUnsaved;

	const auto& text = getSession() == SessionState::Recover
		? messageRecovered
		: messageUnsaved;

	const auto buttons = QMessageBox::Save
		| QMessageBox::Discard
		| QMessageBox::Cancel;

	auto mb = QMessageBox{QMessageBox::Question, title, text, buttons, this};
	int answer = mb.exec();

	if( answer == QMessageBox::Save )
	{
		return( saveProject() );
	}
	else if( answer == QMessageBox::Discard )
	{
		if( getSession() == SessionState::Recover )
		{
			sessionCleanup();
		}
		return( true );
	}

	return( false );
}




void MainWindow::clearKeyModifiers()
{
	m_keyMods.m_ctrl = false;
	m_keyMods.m_shift = false;
	m_keyMods.m_alt = false;
}




void MainWindow::saveWidgetState(QWidget* w, QDomElement& de)
{
	// TODO: Only use one of these
	auto win = qobject_cast<SubWindow*>(w);
	if (!win)
	{
		// Fall back on parent
		win = qobject_cast<SubWindow*>(w->parentWidget());
		if (!win)
		{
			// Still could not find the window - soft fail
			return;
		}
	}

	de.setAttribute("visible", bool{win->widget() && win->widget()->isVisible()});
	de.setAttribute("maximized", win->isMaximized());

	QRect normalGeometry = win->getTrueNormalGeometry();
	de.setAttribute("x", normalGeometry.x());
	de.setAttribute("y", normalGeometry.y() );
	de.setAttribute("width", normalGeometry.width());
	de.setAttribute("height", normalGeometry.height());
}

void MainWindow::restoreWidgetState(QWidget* w, const QDomElement& de)
{
	// TODO: Only use one of these
	auto win = qobject_cast<SubWindow*>(w);
	if (!win)
	{
		// Fall back on parent
		win = qobject_cast<SubWindow*>(w->parentWidget());

		// Still could not find the window - soft fail
		if (!win) { return; }
	}

	const auto normalGeometry = QRect{
		de.attribute("x").toInt(),
		de.attribute("y").toInt(),
		de.attribute("width").toInt(),
		de.attribute("height").toInt(),
	};

	// First restore the window, as attempting to resize a maximized window can cause graphical glitches.
	win->setWindowState(win->windowState() & ~(Qt::WindowMaximized | Qt::WindowMinimized));

	// Then resize it. `QWidget::setGeometry` adjusts the size if it is invalid / under the minimum size.
	win->setGeometry(normalGeometry);

	// Set the window to its correct "maximized?" state.
	auto winState = win->windowState();
	winState.setFlag(Qt::WindowMaximized, de.attribute("maximized").toInt());
	win->setWindowState(winState);

	if (const auto visible = de.attribute("visible"); !visible.isEmpty())
	{
		win->setVisible(visible.toInt());
	}
}

void MainWindow::emptySlot()
{
}



void MainWindow::createNewProject()
{
	if( mayChangeProject(true) )
	{
		Engine::getSong()->createNewProject();
	}
}




void MainWindow::openProject()
{
	if( mayChangeProject(false) )
	{
		FileDialog ofd( this, tr( "Open Project" ), "", tr( "3MS (*.mmp *.mmpz)" ) );

		ofd.setDirectory( ConfigManager::inst()->userProjectsDir() );
		ofd.setFileMode( FileDialog::ExistingFiles );
		if( ofd.exec () == QDialog::Accepted &&
						!ofd.selectedFiles().isEmpty() )
		{
			Song *song = Engine::getSong();

			song->stop();
			setCursor( Qt::WaitCursor );
			song->loadProject( ofd.selectedFiles()[0] );
			setCursor( Qt::ArrowCursor );
		}
	}
}




bool MainWindow::saveProject()
{
	if( Engine::getSong()->projectFileName() == "" )
	{
		return( saveProjectAs() );
	}
	else if( this->guiSaveProject() )
	{
		if( getSession() == SessionState::Recover )
		{
			sessionCleanup();
		}
		return true;
	}
	return false;
}




bool MainWindow::saveProjectAs()
{
	auto optionsWidget = new SaveOptionsWidget(Engine::getSong()->getSaveOptions());
	VersionedSaveDialog sfd( this, optionsWidget, tr( "Save Project" ), "",
			tr( "3MS Project" ) + " (*.mmpz *.mmp);;" +
				tr( "3MS Project Template" ) + " (*.mpt)" );
	QString f = Engine::getSong()->projectFileName();
	if( f != "" )
	{
		sfd.setDirectory( QFileInfo( f ).absolutePath() );
		sfd.selectFile( QFileInfo( f ).fileName() );
	}
	else
	{
		sfd.setDirectory( ConfigManager::inst()->userProjectsDir() );
	}

	// Don't write over file with suffix if no suffix is provided.
	QString suffix = ConfigManager::inst()->value( "app",
							"nommpz" ).toInt() == 0
						? "mmpz"
						: "mmp" ;
	sfd.setDefaultSuffix( suffix );

	if( sfd.exec () == FileDialog::Accepted &&
		!sfd.selectedFiles().isEmpty() && sfd.selectedFiles()[0] != "" )
	{
		QString fname = sfd.selectedFiles()[0] ;
		if( sfd.selectedNameFilter().contains( "(*.mpt)" ) )
		{
			// Remove the default suffix
			fname.remove( "." + suffix );
			if( !sfd.selectedFiles()[0].endsWith( ".mpt" ) )
			{
				if( VersionedSaveDialog::fileExistsQuery( fname + ".mpt",
						tr( "Save project template" ) ) )
				{
					fname += ".mpt";
				}
			}
		}
		if( this->guiSaveProjectAs( fname ) )
		{
			if( getSession() == SessionState::Recover )
			{
				sessionCleanup();
			}
			return true;
		}
	}
	return false;
}




bool MainWindow::saveProjectAsNewVersion()
{
	QString fileName = Engine::getSong()->projectFileName();
	if( fileName == "" )
	{
		return saveProjectAs();
	}
	else
	{
		do 		VersionedSaveDialog::changeFileNameVersion( fileName, true );
		while 	( QFile( fileName ).exists() );

		return this->guiSaveProjectAs( fileName );
	}
}




void MainWindow::saveProjectAsDefaultTemplate()
{
	QString defaultTemplate = ConfigManager::inst()->userTemplateDir() + "default.mpt";

	QFileInfo fileInfo(defaultTemplate);
	if (fileInfo.exists())
	{
		if (QMessageBox::warning(this,
					 tr("Overwrite default template?"),
					 tr("This will overwrite your current default template."),
					 QMessageBox::Ok,
					 QMessageBox::Cancel) != QMessageBox::Ok)
		{
			return;
		}
	}

	Engine::getSong()->saveProjectFile( defaultTemplate );
}




void MainWindow::removeMissingPlugins()
{
	// Collect every effect chain that can hold placeholders:
	// instrument/sample tracks (song + pattern store) and all
	// mixer channels (including master sends' destinations).
	QVector<EffectChain *> chains;
	int dummyInstruments = 0;

	auto collectTrack = [&chains, &dummyInstruments]( Track * track ) {
		if( auto * it = dynamic_cast<InstrumentTrack *>( track ) )
		{
			if( dynamic_cast<DummyInstrument *>( it->instrument() ) )
			{
				++dummyInstruments;
			}
			chains.append( it->audioBusHandle()->effects() );
		}
		else if( auto * st = dynamic_cast<SampleTrack *>( track ) )
		{
			chains.append( st->audioBusHandle()->effects() );
		}
	};

	for( auto * track : Engine::getSong()->tracks() )
	{
		collectTrack( track );
	}
	for( auto * track : Engine::patternStore()->tracks() )
	{
		collectTrack( track );
	}
	for( int i = 0; i < Engine::mixer()->numChannels(); ++i )
	{
		chains.append( &Engine::mixer()->mixerChannel( i )->m_fxChain );
	}

	QVector<QPair<EffectChain *, Effect *>> missing;
	for( auto * chain : chains )
	{
		for( auto * effect : chain->effects() )
		{
			if( dynamic_cast<DummyEffect *>( effect ) )
			{
				missing.append( { chain, effect } );
			}
		}
	}

	if( missing.isEmpty() && dummyInstruments == 0 )
	{
		QMessageBox::information( this, tr( "Missing plugins" ),
			tr( "No missing plugins found in this project." ) );
		return;
	}

	QString text = tr( "Remove %1 missing effect(s) from this project?" )
		.arg( missing.size() );
	if( dummyInstruments > 0 )
	{
		// Instruments cannot be unloaded to a null state (the
		// track invariant is an instrument instance, at worst
		// the silent placeholder), so they are only reported.
		text += QStringLiteral( "\n\n" ) + tr(
			"%1 instrument track(s) also use missing instruments. "
			"They keep their silent placeholder instrument and "
			"can be deleted manually if unwanted." )
			.arg( dummyInstruments );
	}
	if( QMessageBox::question( this, tr( "Remove missing plugins?" ),
			text, QMessageBox::Yes, QMessageBox::No ) != QMessageBox::Yes )
	{
		return;
	}

	for( const auto & [chain, effect] : missing )
	{
		chain->removeEffect( effect );
		effect->deleteLater();
	}

	TextFloat::displayMessage( tr( "Missing plugins removed" ),
		tr( "Removed %1 missing effect(s)." ).arg( missing.size() ),
		embed::getIconPixmap( "whatsthis", 24, 24 ), 3000 );
}




void MainWindow::showSettingsDialog()
{
	SetupDialog sd;
	sd.exec();
}




void MainWindow::aboutLMMS()
{
	AboutDialog(this).exec();
}




void MainWindow::help()
{
	QMessageBox::information( this, tr( "Help not available" ),
				  tr( "Currently there's no help "
						  "available in LMMS.\n"
						  "Please visit "
						  "http://lmms.sf.net/wiki "
						  "for documentation on LMMS." ),
				  QMessageBox::Ok );
}




void MainWindow::toggleWindow( QWidget *window, bool forceShow )
{
	// All "windows" should be inside a SubWindow, because the use of activeSubWindow() depends on it
	auto parent = dynamic_cast<QMdiSubWindow*>(window->parentWidget());
	if (parent == nullptr) { return; }

	if( forceShow ||
		m_workspace->activeSubWindow() != parent ||
		parent->isHidden() )
	{
		parent->show();
		window->show();
		if (window->isEnabled()) { window->setFocus(); }
		else { m_workspace->setActiveSubWindow(parent); }
	}
	else
	{
		parent->hide();
		refocus();
	}
}



void MainWindow::toggleFullscreen()
{
	if ( !isFullScreen() )
	{
		maximized = isMaximized();
		showFullScreen();
	}
	else
	{
		maximized ? showMaximized() : showNormal();
	}
}



/*
 * When an editor window with focus is toggled off, attempt to set focus
 * to the next visible editor window, or if none are visible, set focus
 * to the parent window.
 */
void MainWindow::refocus()
{
	const auto gui = getGUI();

	// Attempt to set the focus on the first of these editors that is not hidden...
	for (auto editorParent : { gui->songEditor()->parentWidget(), gui->patternEditor()->parentWidget(),
		gui->pianoRoll()->parentWidget(), gui->automationEditor()->parentWidget() })
	{
		if (!editorParent->isHidden())
		{
			editorParent->setFocus();
			return;
		}
	}

	// ... otherwise set the focus on the main window.
	this->setFocus();
}




void MainWindow::togglePatternEditorWin( bool forceShow )
{
	toggleWindow( getGUI()->patternEditor(), forceShow );
}




void MainWindow::toggleSongEditorWin()
{
	toggleWindow( getGUI()->songEditor() );
}




void MainWindow::toggleProjectNotesWin()
{
	toggleWindow( getGUI()->getProjectNotes() );
}




void MainWindow::togglePianoRollWin()
{
	toggleWindow( getGUI()->pianoRoll() );
}




void MainWindow::toggleAutomationEditorWin()
{
	toggleWindow( getGUI()->automationEditor() );
}




void MainWindow::toggleMixerWin()
{
	toggleWindow( getGUI()->mixerView() );
}



void MainWindow::toggleMicrotunerWin()
{
	toggleWindow( getGUI()->getMicrotunerConfig() );
}




void MainWindow::updateViewMenu()
{
	m_viewMenu->clear();
	// TODO: get current visibility for these and indicate in menu?
	// Not that it's straight visible <-> invisible, more like
	// not on top -> top <-> invisible
	m_viewMenu->addAction(embed::getIconPixmap( "songeditor" ),
			      tr( "Song Editor" ) + "\tCtrl+1",
			      this, SLOT(toggleSongEditorWin())
		);
	m_viewMenu->addAction(embed::getIconPixmap("pattern_track"),
					tr("Pattern Editor") + "\tCtrl+2",
					this, SLOT(togglePatternEditorWin())
		);
	m_viewMenu->addAction(embed::getIconPixmap( "piano" ),
			      tr( "Piano Roll" ) + "\tCtrl+3",
			      this, SLOT(togglePianoRollWin())
		);
	m_viewMenu->addAction(embed::getIconPixmap( "automation" ),
			      tr( "Automation Editor" ) + "\tCtrl+4",
			      this,
			      SLOT(toggleAutomationEditorWin())
		);
	m_viewMenu->addAction(embed::getIconPixmap( "mixer" ),
			      tr( "Mixer" ) + "\tCtrl+5",
			      this, SLOT(toggleMixerWin())
		);
	m_viewMenu->addAction(embed::getIconPixmap( "controller" ),
			      tr( "Controller Rack" ) + "\tCtrl+6",
			      this, SLOT(toggleControllerRack())
		);
	m_viewMenu->addAction(embed::getIconPixmap( "project_notes" ),
			      tr( "Project Notes" ) + "\tCtrl+7",
			      this, SLOT(toggleProjectNotesWin())
		);

	m_viewMenu->addSeparator();
	
	m_viewMenu->addAction(embed::getIconPixmap( "fullscreen" ),
				tr( "Fullscreen" ) + "\tF11",
				this, SLOT(toggleFullscreen())
		);

	// Explicit QAction + connect: the addAction(text, receiver,
	// functor, shortcut) overload is deprecated in newer Qt and
	// fails the WERROR CI builds.
	auto * sideBarAction = new QAction( tr( "Sidebar" ), this );
	sideBarAction->setShortcut(
		QKeySequence( Qt::CTRL | Qt::SHIFT | Qt::Key_B ) );
	connect( sideBarAction, &QAction::triggered, this,
		[this]( bool checked ) { setSideBarVisible( checked ); } );
	m_viewMenu->addAction( sideBarAction );
	sideBarAction->setCheckable( true );
	sideBarAction->setChecked( m_sideBar && m_sideBar->isVisible() );
	sideBarAction->setShortcutContext( Qt::ApplicationShortcut );

	auto * sideBarRightAction = new QAction( tr( "Sidebar on right" ), this );
	connect( sideBarRightAction, &QAction::triggered, this,
		[this]( bool checked ) { setSideBarOnRight( checked ); } );
	m_viewMenu->addAction( sideBarRightAction );
	sideBarRightAction->setCheckable( true );
	sideBarRightAction->setChecked(
		ConfigManager::inst()->value( "ui", "sidebaronright" ).toInt() );

	m_viewMenu->addSeparator();

	auto * detachAllAction = new QAction(
		embed::getIconPixmap( "detach" ), tr( "Detach all subwindows" ), this );
	detachAllAction->setShortcut(
		QKeySequence{ Qt::CTRL | Qt::SHIFT | Qt::Key_D } );
	connect( detachAllAction, &QAction::triggered, this,
		[this]() { setAllSubWindowsDetached( true ); } );
	m_viewMenu->addAction( detachAllAction );
	auto * attachAllAction = new QAction(
		embed::getIconPixmap( "detach" ), tr( "Attach all subwindows" ), this );
	attachAllAction->setShortcut(
		QKeySequence{ Qt::CTRL | Qt::ALT | Qt::SHIFT | Qt::Key_D } );
	connect( attachAllAction, &QAction::triggered, this,
		[this]() { setAllSubWindowsDetached( false ); } );
	m_viewMenu->addAction( attachAllAction );

	detachAllAction->setShortcutContext(Qt::ApplicationShortcut);
	attachAllAction->setShortcutContext(Qt::ApplicationShortcut);

	m_viewMenu->addSeparator();
	m_viewMenu->addAction(tr("Tile windows"), this, &MainWindow::tileWindows);
	m_viewMenu->addAction(tr("Cascade windows"), this, &MainWindow::cascadeWindows);
	m_viewMenu->addAction(tr("Reset window layout"), this, &MainWindow::resetWindowLayout);
	m_tabbedLayoutAction = m_viewMenu->addAction(tr("Tabbed layout"));
	m_tabbedLayoutAction->setCheckable(true);
	m_tabbedLayoutAction->setChecked(
		m_workspace->viewMode() == QMdiArea::TabbedView );
	connect( m_tabbedLayoutAction, &QAction::triggered, this,
		[this]() { setTabbedLayout( true ); } );
	m_subwindowLayoutAction = m_viewMenu->addAction(tr("Sub-window layout"));
	m_subwindowLayoutAction->setCheckable(true);
	m_subwindowLayoutAction->setChecked(
		m_workspace->viewMode() != QMdiArea::TabbedView );
	connect( m_subwindowLayoutAction, &QAction::triggered, this,
		[this]() { setTabbedLayout( false ); } );

	m_viewMenu->addSeparator();

	// Here we should put all look&feel -stuff from configmanager
	// that is safe to change on the fly. There is probably some
	// more elegant way to do this.
	auto qa = new QAction(tr("Smooth scroll"), this);
	qa->setData("smoothscroll");
	qa->setCheckable( true );
	qa->setChecked( ConfigManager::inst()->value( "ui", "smoothscroll" ).toInt() );
	m_viewMenu->addAction(qa);

	// Not yet.
	/* qa = new QAction(tr( "One instrument track window" ), this);
	qa->setData("oneinstrument");
	qa->setCheckable( true );
	qa->setChecked( ConfigManager::inst()->value( "ui", "oneinstrumenttrackwindow" ).toInt() );
	m_viewMenu->addAction(qa);
	*/

	qa = new QAction(tr( "Enable note labels in piano roll" ), this);
	qa->setData("printnotelabels");
	qa->setCheckable( true );
	qa->setChecked( ConfigManager::inst()->value( "ui", "printnotelabels" ).toInt() );
	m_viewMenu->addAction(qa);

}




void MainWindow::updateConfig( QAction * _who )
{
	QString tag = _who->data().toString();
	bool checked = _who->isChecked();

	if (tag == "tooltips")
	{
		ConfigManager::inst()->setValue( "tooltips", "disabled",
						 QString::number(!checked) );

		if (checked) { qApp->removeEventFilter(this); }
		else { qApp->installEventFilter(this); }

	}
	else if ( tag == "smoothscroll" )
	{
		ConfigManager::inst()->setValue( "ui", "smoothscroll",
						 QString::number(checked) );
	}
	else if ( tag == "oneinstrument" )
	{
		ConfigManager::inst()->setValue( "ui", "oneinstrumenttrackwindow",
						 QString::number(checked) );
	}
	else if ( tag == "printnotelabels" )
	{
		ConfigManager::inst()->setValue( "ui", "printnotelabels",
						 QString::number(checked) );
	}
}



void MainWindow::onToggleMetronome()
{
	Engine::getSong()->metronome().setActive(m_metronomeToggle->isChecked());
}




void MainWindow::toggleControllerRack()
{
	toggleWindow( getGUI()->getControllerRackView() );
}




void MainWindow::updatePlayPauseIcons()
{
	getGUI()->songEditor()->setPauseIcon( false );
	getGUI()->automationEditor()->setPauseIcon( false );
	getGUI()->patternEditor()->setPauseIcon( false );
	getGUI()->pianoRoll()->setPauseIcon( false );

	if( Engine::getSong()->isPlaying() )
	{
		switch( Engine::getSong()->playMode() )
		{
			case Song::PlayMode::Song:
				getGUI()->songEditor()->setPauseIcon( true );
				break;

			case Song::PlayMode::AutomationClip:
				getGUI()->automationEditor()->setPauseIcon( true );
				break;

			case Song::PlayMode::Pattern:
				getGUI()->patternEditor()->setPauseIcon( true );
				break;

			case Song::PlayMode::MidiClip:
				getGUI()->pianoRoll()->setPauseIcon( true );
				break;

			default:
				break;
		}
	}
}


void MainWindow::updateUndoRedoButtons()
{
	// when the edit menu is shown, grey out the undo/redo buttons if there's nothing to undo/redo
	// else, un-grey them
	m_undoAction->setEnabled(Engine::projectJournal()->canUndo());
	m_redoAction->setEnabled(Engine::projectJournal()->canRedo());
}



void MainWindow::undo()
{
	Engine::projectJournal()->undo();
}




void MainWindow::redo()
{
	Engine::projectJournal()->redo();
}




void MainWindow::closeEvent( QCloseEvent * _ce )
{
	if( mayChangeProject(true) )
	{
		// delete recovery file
		if( ConfigManager::inst()->
				value( "ui", "enableautosave" ).toInt() )
		{
			sessionCleanup();
			_ce->accept();
		}
	}
	else
	{
		_ce->ignore();
	}
}




void MainWindow::sessionCleanup()
{
	// delete recover session files
	QFile::remove( ConfigManager::inst()->recoveryFile() );
	setSession( SessionState::Normal );
}




bool MainWindow::eventFilter(QObject* watched, QEvent* event)
{
	const auto isWinDeactivate = [](QEvent* event) -> bool
	{
		if (event->type() == QEvent::WindowDeactivate) { return true; }

		if (event->type() == QEvent::FocusOut)
		{
			auto* fe = static_cast<QFocusEvent*>(event);
			switch (fe->reason())
			{
			case Qt::ActiveWindowFocusReason: [[fallthrough]];
			case Qt::PopupFocusReason: [[fallthrough]];
			case Qt::OtherFocusReason:
				return true;
			default:
				break;
			}
		}

		return false;
	};

	// Keep the workspace background scaled to fill on resize
	if( watched == m_workspace->viewport() && event->type() == QEvent::Resize )
	{
		applyWorkspaceBackground();
	}

	// Clear modifiers when the window has been unfocused (install event filter on the window itself)
	if (dynamic_cast<MainWindow*>(watched) != nullptr && isWinDeactivate(event))
	{
		clearKeyModifiers();
		return QObject::eventFilter(watched, event);
	}

	// Block tooltips globally (install event filter on QApplication instance)
	if (event->type() == QEvent::ToolTip) { return true; }

	return QObject::eventFilter(watched, event);
}




void MainWindow::keyPressEvent( QKeyEvent * _ke )
{
	switch( _ke->key() )
	{
		case Qt::Key_Control: m_keyMods.m_ctrl = true; break;
		case Qt::Key_Shift: m_keyMods.m_shift = true; break;
		case Qt::Key_Alt: m_keyMods.m_alt = true; break;
		case Qt::Key_Space:
		{
			if (Editor::lastPlayedEditor() != nullptr)
			{
				if (m_keyMods.m_shift) { Editor::lastPlayedEditor()->togglePause(); }
				else { Editor::lastPlayedEditor()->togglePlayStop(); }
			}
			break;
		}
		default:
		{
			InstrumentTrackWindow * w =
						InstrumentTrackView::topLevelInstrumentTrackWindow();
			if( w )
			{
				w->pianoView()->keyPressEvent( _ke );
			}
			if( !_ke->isAccepted() )
			{
				QMainWindow::keyPressEvent( _ke );
			}
		}
	}
}




void MainWindow::keyReleaseEvent( QKeyEvent * _ke )
{
	switch( _ke->key() )
	{
		case Qt::Key_Control: m_keyMods.m_ctrl = false; break;
		case Qt::Key_Shift: m_keyMods.m_shift = false; break;
		case Qt::Key_Alt: m_keyMods.m_alt = false; break;
		default:
			if( InstrumentTrackView::topLevelInstrumentTrackWindow() )
			{
				InstrumentTrackView::topLevelInstrumentTrackWindow()->
					pianoView()->keyReleaseEvent( _ke );
			}
			if( !_ke->isAccepted() )
			{
				QMainWindow::keyReleaseEvent( _ke );
			}
	}
}




void MainWindow::timerEvent( QTimerEvent * _te)
{
	emit periodicUpdate();
}





void MainWindow::showTool( QAction * _idx )
{
	PluginView * p = m_tools[m_toolsMenu->actions().indexOf( _idx )];
	p->show();
	p->parentWidget()->show();
	p->setFocus();
}




void MainWindow::browseHelp()
{
	// file:// alternative for offline help
	QString url = "https://lmms.io/documentation/";
	QDesktopServices::openUrl( url );
	// TODO: Handle error
}




void MainWindow::autoSave()
{
	if( !Engine::getSong()->isExporting() &&
		!Engine::getSong()->isLoadingProject() &&
		!RemotePluginBase::isMainThreadWaiting() &&
		!QApplication::mouseButtons() &&
		( ConfigManager::inst()->value( "ui",
				"enablerunningautosave" ).toInt() ||
			! Engine::getSong()->isPlaying() ) )
	{
		Engine::getSong()->saveProjectFile(ConfigManager::inst()->recoveryFile());
		autoSaveTimerReset();  // Reset timer
	}
	else
	{
		// try again in 10 seconds
		if( getAutoSaveTimerInterval() != m_autoSaveShortTime )
		{
			autoSaveTimerReset( m_autoSaveShortTime );
		}
	}
}

void MainWindow::onExportProjectMidi()
{
	FileDialog efd( this );

	efd.setFileMode( FileDialog::AnyFile );

	QStringList types;
	types << tr("MIDI File (*.mid)");
	efd.setNameFilters( types );
	QString base_filename;
	QString const & projectFileName = Engine::getSong()->projectFileName();
	if( !projectFileName.isEmpty() )
	{
		efd.setDirectory( QFileInfo( projectFileName ).absolutePath() );
		base_filename = QFileInfo( projectFileName ).completeBaseName();
	}
	else
	{
		efd.setDirectory( ConfigManager::inst()->userProjectsDir() );
		base_filename = tr( "untitled" );
	}
	efd.selectFile( base_filename + ".mid" );
	efd.setDefaultSuffix( "mid");
	efd.setWindowTitle( tr( "Select file for project-export..." ) );

	efd.setAcceptMode( FileDialog::AcceptSave );


	if( efd.exec() == QDialog::Accepted && !efd.selectedFiles().isEmpty() && !efd.selectedFiles()[0].isEmpty() )
	{
		const QString suffix = ".mid";

		QString export_filename = efd.selectedFiles()[0];
		if (!export_filename.endsWith(suffix)) export_filename += suffix;

		Engine::getSong()->exportProjectMidi(PathUtil::stringToPath(export_filename));
	}
}

void MainWindow::exportProject(bool multiExport)
{
	QString const & projectFileName = Engine::getSong()->projectFileName();

	FileDialog efd( getGUI()->mainWindow() );

	if ( multiExport )
	{
		efd.setFileMode( FileDialog::Directory);
		efd.setWindowTitle( tr( "Select directory for writing exported tracks..." ) );
		if( !projectFileName.isEmpty() )
		{
			efd.setDirectory( QFileInfo( projectFileName ).absolutePath() );
		}
	}
	else
	{
		efd.setFileMode( FileDialog::AnyFile );
		int idx = 0;
		QStringList types;
		while( ProjectRenderer::fileEncodeDevices[idx].m_fileFormat != ProjectRenderer::ExportFileFormat::Count)
		{
			if(ProjectRenderer::fileEncodeDevices[idx].isAvailable()) {
				types << tr(ProjectRenderer::fileEncodeDevices[idx].m_description);
			}
			++idx;
		}
		efd.setNameFilters( types );
		QString baseFilename;
		if( !projectFileName.isEmpty() )
		{
			efd.setDirectory( QFileInfo( projectFileName ).absolutePath() );
			baseFilename = QFileInfo( projectFileName ).completeBaseName();
		}
		else
		{
			efd.setDirectory( ConfigManager::inst()->userProjectsDir() );
			baseFilename = tr( "untitled" );
		}
		efd.selectFile( baseFilename + ProjectRenderer::fileEncodeDevices[0].m_extension );
		efd.setWindowTitle( tr( "Select file for project-export..." ) );
	}

	QString suffix = "wav";
	efd.setDefaultSuffix( suffix );
	efd.setAcceptMode( FileDialog::AcceptSave );

	if( efd.exec() == QDialog::Accepted && !efd.selectedFiles().isEmpty() &&
					 !efd.selectedFiles()[0].isEmpty() )
	{

		QString exportFileName = efd.selectedFiles()[0];
		if ( !multiExport )
		{
			int stx = efd.selectedNameFilter().indexOf( "(*." );
			int etx = efd.selectedNameFilter().indexOf( ")" );

			if ( stx > 0 && etx > stx )
			{
				// Get first extension from selected dropdown.
				// i.e. ".wav" from "WAV-File (*.wav), Dummy-File (*.dum)"
				suffix = efd.selectedNameFilter().mid( stx + 2, etx - stx - 2 ).split( " " )[0].trimmed();

				Qt::CaseSensitivity cs = Qt::CaseSensitive;
#if defined(LMMS_BUILD_APPLE) || defined(LMMS_BUILD_WIN32)
				cs = Qt::CaseInsensitive;
#endif
				exportFileName.remove( "." + suffix, cs );
				if ( efd.selectedFiles()[0].endsWith( suffix ) )
				{
					if( VersionedSaveDialog::fileExistsQuery( exportFileName + suffix,
							tr( "Save project" ) ) )
					{
						exportFileName += suffix;
					}
				}
			}
		}

		ExportProjectDialog epd(exportFileName,
			multiExport ? ExportProjectDialog::Mode::ExportTracks : ExportProjectDialog::Mode::ExportProject,
			getGUI()->mainWindow());
		epd.exec();
	}
}

void MainWindow::handleSaveResult(QString const & filename, bool songSavedSuccessfully)
{
	if (songSavedSuccessfully)
	{
		TextFloat::displayMessage( tr( "Project saved" ), tr( "The project %1 is now saved.").arg( filename ),
				embed::getIconPixmap( "project_save", 24, 24 ), 2000 );
		ConfigManager::inst()->addRecentlyOpenedProject(filename);
		resetWindowTitle();
	}
	else
	{
		TextFloat::displayMessage( tr( "Project NOT saved." ), tr( "The project %1 was not saved!" ).arg(filename),
				embed::getIconPixmap( "error" ), 4000 );
	}
}

bool MainWindow::guiSaveProject()
{
	Song * song = Engine::getSong();
	bool const songSaveResult = song->guiSaveProject();
	handleSaveResult(song->projectFileName(), songSaveResult);

	return songSaveResult;
}

bool MainWindow::guiSaveProjectAs( const QString & filename )
{
	Song * song = Engine::getSong();
	bool const songSaveResult = song->guiSaveProjectAs(filename);
	handleSaveResult(filename, songSaveResult);

	return songSaveResult;
}

void MainWindow::onExportProject()
{
	this->exportProject();
}

void MainWindow::onExportProjectTracks()
{
	this->exportProject(true);
}

void MainWindow::onImportProject()
{
	Song * song = Engine::getSong();

	if (song)
	{
		FileDialog ofd( nullptr, tr( "Import file" ),
				ConfigManager::inst()->userProjectsDir(),
				tr("MIDI sequences") +
				" (*.mid *.midi *.rmi);;" +
				tr("Hydrogen projects") +
				" (*.h2song);;" +
				tr("All file types") +
				" (*.*)");

		ofd.setFileMode( FileDialog::ExistingFiles );
		if( ofd.exec () == QDialog::Accepted && !ofd.selectedFiles().isEmpty() )
		{
			ImportFilter::import( ofd.selectedFiles()[0], song );
		}

		song->setLoadOnLaunch(false);
	}
}

void MainWindow::onSongModified()
{
	// Only update the window title if the code is executed from the GUI main thread.
	// The assumption seems to be that the Song can also be set as modified from other
	// threads. This is not a good design! Copied from the original implementation of
	// Song::setModified.
	if(QThread::currentThread() == this->thread())
	{
		this->resetWindowTitle();
	}
}

void MainWindow::onProjectFileNameChanged()
{
	this->resetWindowTitle();
}


MainWindow::MovableQMdiArea::MovableQMdiArea(QWidget* parent) :
	QMdiArea(parent),
	m_isBeingMoved(false),
	m_lastX(0),
	m_lastY(0)
{}

void MainWindow::MovableQMdiArea::mousePressEvent(QMouseEvent* event)
{
	if (viewMode() == QMdiArea::TabbedView)
	{
		QMdiArea::mousePressEvent(event);
		return;
	}

	const auto pos = position(event);
	m_lastX = pos.x();
	m_lastY = pos.y();
	m_isBeingMoved = true;
	setCursor(Qt::ClosedHandCursor);
}

void MainWindow::MovableQMdiArea::mouseMoveEvent(QMouseEvent* event)
{
	if (viewMode() == QMdiArea::TabbedView)
	{
		QMdiArea::mouseMoveEvent(event);
		return;
	}

	if (m_isBeingMoved == false) { return; }

	int minXBoundary = window()->width() - 100;
	int maxXBoundary = 100;
	int minYBoundary = window()->height() - 100;
	int maxYBoundary = 100;

	int minX = minXBoundary;
	int maxX = maxXBoundary;
	int minY = minYBoundary;
	int maxY = maxYBoundary;

	auto subWindows = subWindowList();
	for (auto* curWindow : subWindows)
	{
		if (curWindow->isVisible())
		{
			minX = std::min(minX, curWindow->x());
			maxX = std::max(maxX, curWindow->x() + curWindow->width());
			minY = std::min(minY, curWindow->y());
			maxY = std::max(maxY, curWindow->y() + curWindow->height());
		}
	}

	const auto pos = position(event);
	int scrollX = m_lastX - pos.x();
	int scrollY = m_lastY - pos.y();

	scrollX = scrollX < 0 && minX >= minXBoundary ? 0 : scrollX;
	scrollX = scrollX > 0 && maxX <= maxXBoundary ? 0 : scrollX;
	scrollY = scrollY < 0 && minY >= minYBoundary ? 0 : scrollY;
	scrollY = scrollY > 0 && maxY <= maxYBoundary ? 0 : scrollY;

	for (auto* curWindow : subWindows)
	{
		// if widgets are maximized, then they shouldn't be moved
		// moving a maximized window's normalGeometry is not implemented because of difficulties
		if (curWindow->isMaximized() == false)
		{
			curWindow->move(curWindow->x() - scrollX, curWindow->y() - scrollY);
		}
	}

	m_lastX = pos.x();
	m_lastY = pos.y();
}

void MainWindow::MovableQMdiArea::mouseReleaseEvent(QMouseEvent* event)
{
	if (viewMode() == QMdiArea::TabbedView)
	{
		QMdiArea::mouseReleaseEvent(event);
		return;
	}

	setCursor(Qt::ArrowCursor);
	m_isBeingMoved = false;
}

} // namespace lmms::gui
