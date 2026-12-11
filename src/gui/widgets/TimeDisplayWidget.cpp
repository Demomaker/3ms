/*
 * TimeDisplayWidget.cpp - widget for displaying current playback time
 *
 * Copyright (c) 2014 Tobias Doerffel <tobydox/at/users.sourceforge.net>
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

#include <QFontDatabase>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>

#include "TimeDisplayWidget.h"
#include "GuiApplication.h"
#include "MainWindow.h"
#include "Engine.h"
#include "Song.h"


namespace lmms::gui
{

TimeDisplayWidget::TimeDisplayWidget( QWidget * parent ) :
	QWidget( parent ),
	m_displayMode( DisplayMode::MinutesSeconds ),
	m_readout( new QLabel( this ) )
{
	// Compact single-line readout (replaces three separate LCD
	// spinboxes). Clicking toggles time units (see mousePressEvent).
	m_readout->setObjectName( QStringLiteral( "timeReadout" ) );
	m_readout->setAlignment( Qt::AlignCenter );

	auto * layout = new QHBoxLayout( this );
	layout->setContentsMargins( 0, 0, 0, 0 );
	layout->setSpacing( 0 );
	layout->addWidget( m_readout );
	// Value font like the editable fields: Gotham Bold when the
	// user has it installed locally (not bundled with 3MS),
	// otherwise the application font in bold.
	QFont font = this->font();
	const QStringList families = QFontDatabase::families();
	if( families.contains( QStringLiteral( "Gotham Bold" ) ) )
	{
		font.setFamily( QStringLiteral( "Gotham Bold" ) );
		font.setBold( false );
	}
	else if( families.contains( QStringLiteral( "Gotham" ) ) )
	{
		font.setFamily( QStringLiteral( "Gotham" ) );
		font.setBold( true );
	}
	else
	{
		font.setBold( true );
	}
	font.setPixelSize( 15 );
	m_readout->setFont( font );
	setMinimumWidth( QFontMetrics( font ).horizontalAdvance( "00:00.000" ) + 12 );

	setMaximumHeight( 32 );

	setToolTip( tr( "Playback position. Click to switch between "
		"minutes:seconds and bars:beats:ticks." ) );

	setDisplayMode( m_displayMode );

	connect( getGUI()->mainWindow(), SIGNAL(periodicUpdate()),
					this, SLOT(updateTime()));
}

void TimeDisplayWidget::setDisplayMode( DisplayMode displayMode )
{
	m_displayMode = displayMode;
	updateTime();
}




void TimeDisplayWidget::updateTime()
{
	Song* s = Engine::getSong();
	if( !s )
	{
		m_readout->setText( QStringLiteral( "0:00.000" ) );
		return;
	}

	switch( m_displayMode )
	{
		case DisplayMode::MinutesSeconds:
		{
			const int msec = s->getMilliseconds();
			m_readout->setText( QStringLiteral( "%1:%2.%3" )
				.arg( msec / 60000 )
				.arg( ( msec / 1000 ) % 60, 2, 10, QLatin1Char( '0' ) )
				.arg( msec % 1000, 3, 10, QLatin1Char( '0' ) ) );
			break;
		}
		case DisplayMode::BarsTicks:
		{
			const int tick = s->getPlayPos().getTicks();
			const int ticksPerBeat = s->ticksPerBar() / s->getTimeSigModel().getNumerator();
			m_readout->setText( QStringLiteral( "%1.%2.%3" )
				.arg( tick / s->ticksPerBar() + 1 )
				.arg( ( tick % s->ticksPerBar() ) / ticksPerBeat + 1 )
				.arg( ( tick % s->ticksPerBar() ) % ticksPerBeat ) );
			break;
		}
		default:
			break;
	}
}




void TimeDisplayWidget::mousePressEvent( QMouseEvent* mouseEvent )
{
	if( mouseEvent->button() == Qt::LeftButton )
	{
		if( m_displayMode == DisplayMode::MinutesSeconds )
		{
			setDisplayMode( DisplayMode::BarsTicks );
		}
		else
		{
			setDisplayMode( DisplayMode::MinutesSeconds );
		}
	}
}

} // namespace lmms::gui