/*
 * CavaVisualizerWidget.cpp - widget rendering CAVA output in the main toolbar
 *
 * Copyright (c) 2026 3MS Developers
 *
 * This file is part of 3MS.
 *
 * 3MS is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 2 of the License, or
 * (at your option) any later version.
 *
 * 3MS is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program.  If not, see <http://www.gnu.org/licenses/>.
 *
 */

#include "CavaVisualizerWidget.h"

#include <fcntl.h>
#include <poll.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QPainter>
#include <QProcess>
#include <QStandardPaths>
#include <QTextStream>

#include "AudioEngine.h"
#include "ConfigManager.h"
#include "Engine.h"

namespace lmms::gui
{

// Power-of-two ring of interleaved s16 samples between the
// audio-thread master tap (producer) and the FIFO writer thread.
static constexpr std::size_t RING_SIZE = 1 << 19;
static constexpr std::size_t RING_MASK = RING_SIZE - 1;

CavaVisualizerWidget::CavaVisualizerWidget( QWidget * parent ) :
	QWidget( parent ),
	m_process( new QProcess( this ) ),
	m_ring( RING_SIZE )
{
	setAutoFillBackground( false );
	connect( m_process, &QProcess::readyReadStandardOutput,
		this, &CavaVisualizerWidget::readProcessOutput );
	updateSize();
}



CavaVisualizerWidget::~CavaVisualizerWidget()
{
	stopProcess();
}



bool CavaVisualizerWidget::cavaAvailable()
{
	return !QStandardPaths::findExecutable( QStringLiteral( "cava" ) ).isEmpty();
}



void CavaVisualizerWidget::updateSize()
{
	const int bars = qBound( 4, ConfigManager::inst()->value(
		"ui", "cavabars", "24" ).toInt(), 96 );
	// 4px bars + 2px gaps, plus a little padding
	setFixedSize( bars * 6 + 4, 56 );
}



QString CavaVisualizerWidget::writeConfig()
{
	const QString dir = QStandardPaths::writableLocation(
		QStandardPaths::CacheLocation ) + QStringLiteral( "/3ms" );
	QDir().mkpath( dir );
	const QString path = dir + QStringLiteral( "/cava.conf" );

	const int bars = qBound( 4, ConfigManager::inst()->value(
		"ui", "cavabars", "24" ).toInt(), 96 );
	const int sensitivity = qBound( 1, ConfigManager::inst()->value(
		"ui", "cavasensitivity", "100" ).toInt(), 400 );

	QFile file( path );
	if( file.open( QIODevice::WriteOnly | QIODevice::Truncate ) )
	{
		QTextStream out( &file );
		out << "[general]\n"
			<< "framerate = 60\n"
			<< "autosens = 1\n"
			<< "sensitivity = " << sensitivity << "\n"
			<< "bars = " << bars << "\n\n"
			<< "[input]\n"
			<< "method = fifo\n"
			<< "source = " << m_fifoPath << "\n"
			<< "sample_rate = " << Engine::audioEngine()->outputSampleRate() << "\n"
			<< "sample_bits = 16\n"
			<< "channels = 2\n\n"
			<< "[output]\n"
			<< "method = raw\n"
			<< "data_format = ascii\n"
			<< "ascii_max_range = 1000\n\n"
			<< "[smoothing]\n"
			<< "noise_reduction = 77\n";
	}
	return path;
}



void CavaVisualizerWidget::onMasterFrames( const SampleFrame * frames, f_cnt_t count )
{
	const std::lock_guard lock( m_ringMutex );
	for( f_cnt_t i = 0; i < count; ++i )
	{
		for( int ch = 0; ch < DEFAULT_CHANNELS; ++ch )
		{
			if( m_ringWrite - m_ringRead >= RING_SIZE )
			{
				// Ring full (consumer stalled): drop samples
				// rather than blocking the audio thread.
				return;
			}
			const float sample = qBound( -1.0f, frames[i][ch], 1.0f );
			m_ring[m_ringWrite & RING_MASK] =
				static_cast<int16_t>( sample * 32767.0f );
			++m_ringWrite;
		}
	}
	m_ringCv.notify_one();
}



void CavaVisualizerWidget::writerLoop()
{
	int fd = -1;
	std::vector<int16_t> chunk( 4096 );

	while( !m_writerStop.load() )
	{
		if( fd < 0 )
		{
			fd = ::open( m_fifoPath.toUtf8().constData(),
				O_WRONLY | O_NONBLOCK );
			if( fd < 0 )
			{
				// ENXIO until cava opens the read end
				std::this_thread::sleep_for( std::chrono::milliseconds( 50 ) );
				continue;
			}
		}

		std::size_t toRead = 0;
		{
			std::unique_lock lock( m_ringMutex );
			m_ringCv.wait_for( lock, std::chrono::milliseconds( 100 ),
				[this]() { return m_ringWrite != m_ringRead || m_writerStop.load(); } );
			const std::size_t available = m_ringWrite - m_ringRead;
			toRead = std::min( available, chunk.size() );
			for( std::size_t i = 0; i < toRead; ++i )
			{
				chunk[i] = m_ring[( m_ringRead + i ) & RING_MASK];
			}
			m_ringRead += toRead;
		}
		if( toRead == 0 )
		{
			continue;
		}

		// Write the chunk, tolerating short writes; reopen on EPIPE
		std::size_t written = 0;
		const std::size_t totalBytes = toRead * sizeof( int16_t );
		bool dead = false;
		while( written < totalBytes && !m_writerStop.load() )
		{
			struct pollfd pfd {};
			pfd.fd = fd;
			pfd.events = POLLOUT;
			const int ready = ::poll( &pfd, 1, 100 );
			if( ready <= 0 )
			{
				continue;
			}
			if( pfd.revents & ( POLLERR | POLLHUP ) )
			{
				dead = true;
				break;
			}
			const ssize_t n = ::write( fd,
				reinterpret_cast<const char *>( chunk.data() )
					+ written, totalBytes - written );
			if( n < 0 )
			{
				if( errno == EINTR )
				{
					continue;
				}
				dead = true;
				break;
			}
			written += static_cast<std::size_t>( n );
		}
		if( dead )
		{
			::close( fd );
			fd = -1;
		}
	}

	if( fd >= 0 )
	{
		::close( fd );
	}
}



void CavaVisualizerWidget::startProcess()
{
	if( m_process->state() != QProcess::NotRunning || !cavaAvailable() )
	{
		return;
	}

	// FIFO carrying our master mix to cava's fifo input
	const QString dir = QStandardPaths::writableLocation(
		QStandardPaths::CacheLocation ) + QStringLiteral( "/3ms" );
	QDir().mkpath( dir );
	m_fifoPath = dir + QStringLiteral( "/cava.fifo" );
	if( ::mkfifo( m_fifoPath.toUtf8().constData(), 0600 ) != 0
		&& errno != EEXIST )
	{
		qWarning() << "CAVA: cannot create FIFO at" << m_fifoPath;
		return;
	}

	Engine::audioEngine()->setMasterTap(
		[this]( std::span<const SampleFrame> frames ) {
			onMasterFrames( frames.data(), static_cast<f_cnt_t>( frames.size() ) );
		} );

	updateSize();
	m_values.clear();
	m_buffer.clear();
	m_process->start( QStringLiteral( "cava" ),
		{ QStringLiteral( "-p" ), writeConfig() } );

	m_writerStop = false;
	m_writerThread = std::thread( [this]() { writerLoop(); } );
}



void CavaVisualizerWidget::stopProcess()
{
	// During application shutdown the AudioEngine may already
	// be destroyed (MainWindow teardown order); never touch it
	// then. The engine stops its audio thread before dying, so
	// a still-registered tap is safely discarded with it.
	if( !QCoreApplication::closingDown() )
	{
		Engine::audioEngine()->setMasterTap( nullptr );
	}

	m_writerStop = true;
	m_ringCv.notify_all();
	if( m_writerThread.joinable() )
	{
		m_writerThread.join();
	}

	if( m_process->state() != QProcess::NotRunning )
	{
		m_process->terminate();
		if( !m_process->waitForFinished( 500 ) )
		{
			m_process->kill();
		}
	}
	m_values.clear();
	update();
}



void CavaVisualizerWidget::restartProcess()
{
	stopProcess();
	if( isVisible() )
	{
		startProcess();
	}
}



void CavaVisualizerWidget::readProcessOutput()
{
	m_buffer += m_process->readAllStandardOutput();
	const auto lines = m_buffer.split( '\n' );
	if( lines.size() > 1 )
	{
		// Keep the trailing partial line for the next read
		m_buffer = lines.last();
		for( int i = 0; i < lines.size() - 1; ++i )
		{
			const auto parts = lines[i].split( ';' );
			QVector<double> values;
			values.reserve( parts.size() );
			for( const auto & part : parts )
			{
				if( part.isEmpty() )
				{
					continue;
				}
				values.append( qBound( 0.0, part.toDouble() / 1000.0, 1.0 ) );
			}
			if( !values.isEmpty() )
			{
				m_values = values;
			}
		}
		update();
	}
}



void CavaVisualizerWidget::showEvent( QShowEvent * event )
{
	QWidget::showEvent( event );
	startProcess();
}



void CavaVisualizerWidget::hideEvent( QHideEvent * event )
{
	stopProcess();
	QWidget::hideEvent( event );
}



void CavaVisualizerWidget::paintEvent( QPaintEvent * )
{
	if( m_values.isEmpty() )
	{
		return;
	}

	QPainter p( this );
	p.setRenderHint( QPainter::Antialiasing );

	const int barGap = 2;
	const float barWidth = static_cast<float>( width() - ( m_values.size() - 1 ) * barGap )
		/ static_cast<float>( m_values.size() );

	QLinearGradient gradient( 0, height(), 0, 0 );
	gradient.setColorAt( 0.0, QColor( "#37d67a" ) );
	gradient.setColorAt( 0.55, QColor( "#f5d76e" ) );
	gradient.setColorAt( 0.8, QColor( "#e67e22" ) );
	gradient.setColorAt( 1.0, QColor( "#e74c3c" ) );
	p.setBrush( gradient );
	p.setPen( Qt::NoPen );

	const float availHeight = height() - 4;
	for( int i = 0; i < m_values.size(); ++i )
	{
		const float barHeight = static_cast<float>( m_values[i] ) * availHeight;
		if( barHeight < 1.0f )
		{
			continue;
		}
		const float x = i * ( barWidth + barGap );
		p.drawRoundedRect( QRectF( x, height() - barHeight, barWidth, barHeight ), 1.5, 1.5 );
	}
}

} // namespace lmms::gui
