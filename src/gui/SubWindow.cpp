/*
 * SubWindow.cpp - Implementation of QMdiSubWindow that correctly tracks
 *   the geometry that windows should be restored to.
 *   Workaround for https://bugreports.qt.io/browse/QTBUG-256
 *   This implementation adds a custom themed title bar to
 *   the subwindow.
 *
 * Copyright (c) 2015 Colin Wallace <wallace.colin.a@gmail.com>
 * Copyright (c) 2016 Steffen Baranowsky <baramgb@freenet.de>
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

#include "SubWindow.h"

#include <algorithm>

#include <QGraphicsDropShadowEffect>
#include <QCloseEvent>
#include <QGuiApplication>
#include <QLabel>
#include <QLayout>
#include <QMdiArea>
#include <QMetaMethod>
#include <QMoveEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QTimer>
#include <QStyleOption>
#include <QStyleOptionTitleBar>
#include <QWindow>

#include "GuiApplication.h"
#include "MainWindow.h"

#include "ConfigManager.h"
#include "embed.h"

namespace lmms::gui
{


SubWindow::SubWindow(QWidget* parent, Qt::WindowFlags windowFlags)
	: QMdiSubWindow{parent, windowFlags}
	, m_buttonSize{17, 17}
	, m_titleBarHeight{titleBarHeight()}
	, m_hasFocus{false}
	, m_isDetachable{true}
{
	// initialize the tracked geometry to whatever Qt thinks the normal geometry currently is.
	// this should always work, since QMdiSubWindows will not start as maximized
	m_trackedNormalGeom = normalGeometry();

	// close, maximize, restore, and detach buttons
	auto createButton = [this](const QString& buttonName, const QString& tooltip) -> QPushButton* {
		auto button = new QPushButton{this};
		button->setObjectName(buttonName);
		button->resize(m_buttonSize);
		button->setFocusPolicy(Qt::NoFocus);
		button->setCursor(Qt::ArrowCursor);
		button->setAttribute(Qt::WA_NoMousePropagation);
		button->setToolTip(tooltip);
		return button;
	};
	m_closeBtn = createButton("btn-close", tr("Close"));
	connect(m_closeBtn, &QPushButton::clicked, this, &QWidget::close);

	m_maximizeBtn = createButton("btn-maximize", tr("Maximize"));
	connect(m_maximizeBtn, &QPushButton::clicked, this, &QWidget::showMaximized);

	m_restoreBtn = createButton("btn-restore", tr("Restore"));
	connect(m_restoreBtn, &QPushButton::clicked, this, &QWidget::showNormal);

	m_detachBtn = createButton("btn-detach", tr("Detach"));
	connect(m_detachBtn, &QPushButton::clicked, this, &SubWindow::detach);

	// QLabel for the window title and the shadow effect
	m_shadow = new QGraphicsDropShadowEffect();
	m_shadow->setColor( m_textShadowColor );
	m_shadow->setXOffset( 1 );
	m_shadow->setYOffset( 1 );

	m_windowTitle = new QLabel( this );
	m_windowTitle->setFocusPolicy( Qt::NoFocus );
	m_windowTitle->setAttribute( Qt::WA_TransparentForMouseEvents, true );
	m_windowTitle->setGraphicsEffect( m_shadow );

	layout()->setSizeConstraint(QLayout::SetMinAndMaxSize);

	// Disable the minimize button and make sure that the custom window hint is set
	setWindowFlags((this->windowFlags() & ~Qt::WindowMinimizeButtonHint) | Qt::CustomizeWindowHint);

	connect(mdiArea(), &QMdiArea::subWindowActivated, this, &SubWindow::focusChanged);
}




void SubWindow::paintEvent( QPaintEvent * )
{
	// In tabbed workspace mode the QMdiArea tab bar already shows the
	// title and close button; painting our own titlebar would duplicate
	// it, so skip painting entirely (see adjustTitleBar).
	if( mdiArea() && mdiArea()->viewMode() == QMdiArea::TabbedView && !isDetached() )
	{
		return;
	}

	// The titlebar is painted even when maximized: it forms a slim
	// app-level title row directly below the main toolbar, with the
	// editor title and restore/close buttons (see adjustTitleBar).
	QPainter p( this );
	p.setRenderHint(QPainter::Antialiasing);

	const bool isActive = windowState() & Qt::WindowActive;

	//Create the titlebar with 2 overlapping rectangles, with one rounded.
	QPainterPath path;
	path.setFillRule(Qt::WindingFill);
	path.addRoundedRect(QRect(0, 0, width(), 20), m_topRadius, m_topRadius);
	path.addRect(0, 10, width(), m_titleBarHeight-10);

	p.fillPath(path, isActive ? activeColor() : p.pen().brush());

	//Border + main window body below the titlebar.
	//With a workspace background image configured, draw only the
	//border outline and leave the body transparent so the image
	//shows through the dimmed editor layers.
	if( ConfigManager::inst()->backgroundPicFile().isEmpty() )
	{
		p.fillRect(0, m_titleBarHeight, width(), height() - m_titleBarHeight, borderColor());
		p.fillRect(1, m_titleBarHeight, width() - 2, height() - m_titleBarHeight - 1, m_backgroundColor);
	}
	else
	{
		p.setPen( QPen( borderColor() ) );
		p.drawRect( 0, m_titleBarHeight, width() - 1, height() - m_titleBarHeight - 1 );
	}

	// window icon
	if( widget() )
	{
		QPixmap winicon( widget()->windowIcon().pixmap( m_buttonSize ) );
		p.drawPixmap( 3, 3, m_buttonSize.width(), m_buttonSize.height(), winicon );
	}
}




void SubWindow::changeEvent( QEvent *event )
{
	QMdiSubWindow::changeEvent( event );

	if( event->type() == QEvent::WindowTitleChange
		|| event->type() == QEvent::WindowStateChange )
	{
		adjustTitleBar();
	}
}




void SubWindow::setVisible(bool visible)
{
	// Swallow Qt's activation-shuffle re-show right after a
	// tabbed-mode close removed us from the area: QMdiArea calls
	// showNormal()/showMaximized() (non-virtual, cannot be
	// intercepted) on the outgoing subwindow while activating the
	// neighbor, which funnels into setVisible(true) here and
	// would resurrect the just-closed tab via the reattach path
	// below. A deliberate reopen (toolbar toggle etc.) happens
	// well after this grace window.
	if( visible && m_closedByUser && !mdiArea() && m_closedTimer.isValid()
		&& m_closedTimer.elapsed() <= 300 )
	{
		return;
	}

	// Reattach after a tabbed-mode close removed us from the area
	// (see closeEvent): the editor widget outlives the tab, and
	// toggling/showing it again should bring its tab back.
	if( visible && !isDetached() && widget() && !mdiArea() && !m_reattaching )
	{
		if( auto * mainWindow = getGUI() ? getGUI()->mainWindow() : nullptr )
		{
			m_closedByUser = false;
			m_reattaching = true;
			mainWindow->workspace()->addSubWindow( this );
			m_reattaching = false;
		}
	}

	if (widget() && (isDetached() || visible))
	{
		// When detached, top-level window is the child widget itself. (This is janky and is best changed at some point.)
		// For that reason we forward show/hide to the child widget, and don't touch the hidden attached window frame.
		widget()->setVisible(visible);
	}
	if (!isDetached())
	{
		// When attached, visibility of the actual window is controlled by SubWindow.
		// Nevertheless, the subwindow contents still need to be visible, which is addressed above.
		QMdiSubWindow::setVisible(visible);
	}
}




void SubWindow::closeEvent(QCloseEvent* event)
{
	// Tab-bar close button (and the titlebar close button) in
	// tabbed mode: take the tab out of the tray entirely instead
	// of leaving a disabled tab behind. The subwindow and its
	// editor widget stay alive outside the area; showing the
	// editor again re-adds the subwindow (see setVisible).
	if( !isDetached() && mdiArea()
		&& mdiArea()->viewMode() == QMdiArea::TabbedView )
	{
		// Set before removal: QMdiArea's activation shuffle may
		// re-show this subwindow while removing/activating the
		// neighbor; setVisible() swallows those during the grace
		// window (see there).
		m_closedByUser = true;
		m_closedTimer.restart();
		auto * area = mdiArea();
		area->removeSubWindow( this );
		if( widget() )
		{
			widget()->hide();
		}
		hide();

		// The neighbor tab Qt activates in our place can come up
		// blank (same first-activation layout issue as at
		// startup), or not be shown at all (the area's active
		// pointer is stale and every other page is hidden by our
		// tab system). Run the usual activation sequence for the
		// area's active subwindow, falling back to the first
		// remaining one.
		QTimer::singleShot( 0, area, [area, this]() {
			QMdiSubWindow * active = area->activeSubWindow();
			if( !active || active == this )
			{
				active = nullptr;
				for( auto * sub : area->subWindowList() )
				{
					if( sub != this )
					{
						active = sub;
						break;
					}
				}
			}
			if( active && active != this )
			{
				area->setActiveSubWindow( active );
				active->show();
				active->showMaximized();
				if( auto * mainWindow = getGUI() ? getGUI()->mainWindow() : nullptr )
				{
					mainWindow->scheduleHideOtherSubWindows( active );
				}
			}
		} );

		event->accept();
		return;
	}

	QMdiSubWindow::closeEvent( event );
}



void SubWindow::showEvent(QShowEvent* e)
{
	if (ConfigManager::inst()->value("ui", "detachbehavior", "show") == "detached") { detach(); }
	if (isDetached())
	{
		widget()->setWindowState((widget()->windowState() & ~Qt::WindowMinimized) | Qt::WindowActive);
	}
}




bool SubWindow::isDetachable() const
{
	return m_isDetachable;
}




void SubWindow::setDetachable(bool on)
{
	m_isDetachable = on;
}




bool SubWindow::isDetached() const
{
	// widget() is null while the subwindow is being constructed
	// or restored (e.g. setVisible during widget-state restore
	// on project load) - treat that as not detached
	return widget() && widget()->windowFlags().testFlag(Qt::Window);
}




void SubWindow::setDetached(bool on)
{
	if (on) { detach(); }
	else { attach(); }
}




void SubWindow::elideText( QLabel *label, QString text )
{
	QFontMetrics metrix( label->font() );
	int width = label->width() - 2;
	QString clippedText = metrix.elidedText( text, Qt::ElideRight, width );
	label->setText( clippedText );
}




/**
 * @brief SubWindow::getTrueNormalGeometry
 * 
 *  same as QWidet::normalGeometry, but works properly under X11
 *  see https://bugreports.qt.io/browse/QTBUG-256
 */
QRect SubWindow::getTrueNormalGeometry() const
{
	return m_trackedNormalGeom;
}




QBrush SubWindow::activeColor() const
{
	return m_activeColor;
}




QColor SubWindow::textShadowColor() const
{
	return m_textShadowColor;
}




QColor SubWindow::borderColor() const
{
	return m_borderColor;
}




void SubWindow::setActiveColor( const QBrush & b )
{
	m_activeColor = b;
}




void SubWindow::setTextShadowColor( const QColor & c )
{
	m_textShadowColor = c;
}




void SubWindow::setBorderColor( const QColor &c )
{
	m_borderColor = c;
}




void SubWindow::detach()
{
	if (!isDetachable() || isDetached()) { return; }

	const auto pos = mapToGlobal(widget()->pos());
	const bool shown = isVisible();

	auto flags = windowFlags();
	flags |= Qt::Window;
	flags &= ~Qt::SubWindow;
	flags |= Qt::WindowMinimizeButtonHint;

	hide();
	widget()->setWindowFlags(flags);

	if (shown) { widget()->show(); }

	widget()->move(pos);
}

void SubWindow::attach()
{
	if (!isDetached()) { return; }

	const bool shown = widget()->isVisible();

	auto frame = widget()->geometry();
	frame.moveTo(mdiArea()->mapFromGlobal(frame.topLeft()));
	frame += decorationMargins();

	// Make sure the window fully fits on screen
	frame.setSize({
		std::min(frame.width(), mdiArea()->width()),
		std::min(frame.height(), mdiArea()->height())
	});

	frame.moveTo(
		std::clamp(frame.left(), 0, mdiArea()->rect().width() - frame.width()),
		std::clamp(frame.top(), 0, mdiArea()->rect().height() - frame.height())
	);

	auto flags = windowFlags();
	flags &= ~Qt::Window;
	flags |= Qt::SubWindow;
	flags &= ~Qt::WindowMinimizeButtonHint;
	widget()->setWindowFlags(flags);

	if (shown)
	{
		widget()->show();
		show();
	}

	if (QGuiApplication::platformName() == "wayland")
	{
		// Workaround for wayland reporting position as 0-0
		// See https://doc.qt.io/qt-6.9/application-windows.html#wayland-peculiarities
		resize(frame.size());
	}
	else
	{
		setGeometry(frame);
	}
}



int SubWindow::titleBarHeight() const
{
	QStyleOptionTitleBar so;
	so.titleBarState = Qt::WindowActive; // kThemeStateActiv
	so.titleBarFlags = Qt::Window;
	return style()->pixelMetric(QStyle::PM_TitleBarHeight, &so, this);
}




int SubWindow::frameWidth() const
{
	QStyleOptionFrame so;
	return style()->pixelMetric(QStyle::PM_MdiSubWindowFrameWidth, &so, this);
}




QMargins SubWindow::decorationMargins() const
{
	return {
		frameWidth(),     // left
		titleBarHeight(), // top
		frameWidth(),     // right
		frameWidth()      // bottom
	};
}




void SubWindow::updateTitleBar()
{
	adjustTitleBar();
}


void SubWindow::moveEvent( QMoveEvent * event )
{
	QMdiSubWindow::moveEvent( event );
	// if the window was moved and ISN'T minimized/maximized/fullscreen,
	// then save the current position
	if( !isMaximized() && !isMinimized() && !isFullScreen() )
	{
		m_trackedNormalGeom.moveTopLeft( event->pos() );
	}
}




void SubWindow::adjustTitleBar()
{
	// The titlebar is also shown when maximized: it sits as a slim
	// app-level title row below the main toolbar showing the editor
	// title. The custom window buttons stay hidden while maximized
	// (double-clicking the title row restores the window, as with
	// QMdiSubWindow's native titlebar); they are only shown in the
	// normal floating state. (Previously everything was hidden when
	// maximized, which left the subwindow's controls apparently
	// floating at the main toolbar level.)
	//
	// QMdiSubWindow's internal layout drops the titlebar margin when
	// maximized (the child would cover the band and buttons), so
	// re-apply our decoration margins unconditionally: the child
	// stays inset below the title row in both states.
	if( mdiArea() && mdiArea()->viewMode() == QMdiArea::TabbedView && !isDetached() )
	{
		// Tabbed mode: the area's tab bar provides title/close; hide
		// our custom titlebar widgets and reclaim its height.
		if( layout() )
		{
			layout()->setContentsMargins(
				frameWidth(), 0, frameWidth(), frameWidth() );
			layout()->setSizeConstraint( QLayout::SetDefaultConstraint );
		}
		m_closeBtn->hide();
		m_maximizeBtn->hide();
		m_restoreBtn->hide();
		m_detachBtn->hide();
		m_windowTitle->hide();
		return;
	}

	if( layout() )
	{
		// QMdiSubWindow's internal layout already reserves the
		// titlebar height above the child widget; adding our own
		// titlebar-height top margin on top of that doubles the
		// band (a ~40px mostly-empty strip above the editor).
		// Keep only the frame width here - the painted custom
		// titlebar occupies Qt's reserved band.
		layout()->setContentsMargins(
			frameWidth(), frameWidth(), frameWidth(), frameWidth() );
	}

	// Title adjustments
	m_windowTitle->show();
	m_windowTitle->setToolTip( isMaximized()
		? tr( "Double-click to restore the window" ) : QString() );

	// button adjustments
	m_maximizeBtn->hide();
	m_restoreBtn->hide();
	m_detachBtn->hide();
	m_closeBtn->show();

	const int rightSpace = 3;
	const int buttonGap = 1;
	const int menuButtonSpace = 24;

	auto buttonPos = QPoint{width() - rightSpace - m_buttonSize.width(), 3};
	const auto buttonStep = QPoint{m_buttonSize.width() + buttonGap, 0};

	// the buttonBarWidth depends on the number of buttons.
	// we need it to calculate the width of window title label
	int buttonBarWidth = rightSpace + m_buttonSize.width();

	// set the buttons on their positions.
	// the close button is always needed and on the rightButtonPos
	m_closeBtn->move(buttonPos);
	buttonPos -= buttonStep;

	// here we ask: is the Subwindow maximizable and
	// then we set the buttons and show them if needed
	if( windowFlags() & Qt::WindowMaximizeButtonHint )
	{
		buttonBarWidth = buttonBarWidth + m_buttonSize.width() + buttonGap;
		m_maximizeBtn->move(buttonPos);
		m_restoreBtn->move(buttonPos);
		if (!isMaximized())
		{
			m_maximizeBtn->show();
			buttonPos -= buttonStep;
		}
	}

	// Restore is shown when minimized (kept for projects saved by
	// older versions with minimized windows) and when maximized
	// (returns the window to its normal size).
	if (isMinimized() || isMaximized())
	{
		m_restoreBtn->show();
		buttonPos -= buttonStep;
	}

	// Detaching a maximized window makes no sense; hide the button.
	if (isDetachable() && !isMaximized())
	{
		m_detachBtn->move(buttonPos);
		m_detachBtn->show();
		buttonBarWidth = buttonBarWidth + m_buttonSize.width() + buttonGap;
	}

	if( widget() )
	{
		// title QLabel adjustments
		m_windowTitle->setAlignment( Qt::AlignHCenter );
		m_windowTitle->setFixedWidth( widget()->width() - ( menuButtonSpace + buttonBarWidth ) );
		m_windowTitle->move( menuButtonSpace,
			( m_titleBarHeight / 2 ) - ( m_windowTitle->sizeHint().height() / 2 ) - 1 );

		// if minimized we can't use widget()->width(). We have to hard code the width,
		// as the width of all minimized windows is the same.
		if( isMinimized() )
		{
			m_windowTitle->setFixedWidth( 120 );
		}

		// truncate the label string if the window is to small. Adds "..."
		elideText( m_windowTitle, widget()->windowTitle() );
		m_windowTitle->setTextInteractionFlags( Qt::NoTextInteraction );
		m_windowTitle->adjustSize();
	}
}



void SubWindow::focusChanged( QMdiSubWindow *subWindow )
{
	if( m_hasFocus && subWindow != this )
	{
		m_hasFocus = false;
		emit focusLost();
	}
	else if( subWindow == this )
	{
		m_hasFocus = true;
	}
}




void SubWindow::resizeEvent( QResizeEvent * event )
{
	// When the parent QMdiArea gets resized, maximized subwindows also gets resized, if any.
	// In that case, we should call QMdiSubWindow::resizeEvent first
	// to ensure we get the correct window state.
	QMdiSubWindow::resizeEvent( event );
	adjustTitleBar();

	// if the window was resized and ISN'T minimized/maximized/fullscreen,
	// then save the current size
	if( !isMaximized() && !isMinimized() && !isFullScreen() )
	{
		m_trackedNormalGeom.setSize( event->size() );
	}
}




bool SubWindow::eventFilter(QObject* obj, QEvent* event)
{
	if (obj != static_cast<QObject*>(widget()))
	{
		return QMdiSubWindow::eventFilter(obj, event);
	}

	switch (event->type())
	{
		case QEvent::Close:
			if (isDetached())
			{
				QString detachBehavior = ConfigManager::inst()->value("ui", "detachbehavior", "show");
				if (detachBehavior == "show")
				{
					attach();
					event->ignore();
					return true;
				}
				else if (detachBehavior == "hide")
				{
					attach();
					hide();
					event->ignore();
					return QMdiSubWindow::eventFilter(obj, event);
				}
				else if (detachBehavior == "detached")
				{
					event->accept();
					return QMdiSubWindow::eventFilter(obj, event);
				}
			}
			else
			{
				hide();
			}
			return QMdiSubWindow::eventFilter(obj, event);
			
		case QEvent::Hide:
			// In tabbed mode QMdiArea manages subwindow sizes itself;
			// a MinAndMax constraint would keep the activated page at
			// its floating size instead of filling the workspace.
			layout()->setSizeConstraint(
				(mdiArea() && mdiArea()->viewMode() == QMdiArea::TabbedView && !isDetached())
					? QLayout::SetDefaultConstraint
					: QLayout::SetNoConstraint);
			return QMdiSubWindow::eventFilter(obj, event);

		case QEvent::Show:
			layout()->setSizeConstraint(
				(mdiArea() && mdiArea()->viewMode() == QMdiArea::TabbedView && !isDetached())
					? QLayout::SetDefaultConstraint
					: QLayout::SetMinAndMaxSize);
			return QMdiSubWindow::eventFilter(obj, event);

		default:
			return QMdiSubWindow::eventFilter(obj, event);
	}
}


} // namespace lmms::gui
