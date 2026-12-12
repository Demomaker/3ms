/*
 * CavaVisualizerWidget.h - widget rendering CAVA output in the main toolbar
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

#ifndef LMMS_GUI_CAVA_VISUALIZER_WIDGET_H
#define LMMS_GUI_CAVA_VISUALIZER_WIDGET_H

#include <atomic>
#include <cstdint>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <vector>

#include <QWidget>

#include "LmmsTypes.h"
#include "SampleFrame.h"

class QProcess;

namespace lmms::gui
{

//! @brief Spectrum visualizer fed by the external `cava` process
//! (raw ASCII output mode). CAVA reads only 3MS's own master mix
//! from a FIFO that an audio-thread tap feeds (s16le), so the
//! bars show the song/project output on any audio backend -
//! not other applications playing through the same device.
//! Started on show, stopped on hide; bar count/sensitivity
//! come from settings and are written to a generated config.
class CavaVisualizerWidget : public QWidget
{
	Q_OBJECT
public:
	explicit CavaVisualizerWidget( QWidget * parent = nullptr );
	~CavaVisualizerWidget() override;

	static bool cavaAvailable();

	//! @brief Regenerate the cava config and relaunch the process
	//! (if visible), applying current settings.
	void restartProcess();

protected:
	void showEvent( QShowEvent * event ) override;
	void hideEvent( QHideEvent * event ) override;
	void paintEvent( QPaintEvent * event ) override;

private:
	void startProcess();
	void stopProcess();
	void readProcessOutput();
	void updateSize();
	QString writeConfig();
	void onMasterFrames( const SampleFrame * frames, f_cnt_t count );
	void writerLoop();

	QProcess * m_process = nullptr;
	QVector<double> m_values;
	QByteArray m_buffer;

	QString m_fifoPath;
	std::thread m_writerThread;
	std::atomic<bool> m_writerStop{ false };
	std::mutex m_ringMutex;
	std::condition_variable m_ringCv;
	std::vector<int16_t> m_ring;
	std::size_t m_ringWrite = 0;
	std::size_t m_ringRead = 0;
};

} // namespace lmms::gui

#endif // LMMS_GUI_CAVA_VISUALIZER_WIDGET_H
