/*
 * GroupTrackView.cpp
 *
 * Copyright (c) 2026 3MS contributors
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
 */

#include "GroupTrackView.h"

#include <QLayout>

#include "embed.h"
#include "Engine.h"
#include "Song.h"
#include "TrackContainerView.h"
#include "TrackLabelButton.h"

namespace lmms::gui
{

GroupTrackView::GroupTrackView(GroupTrack* gt, TrackContainerView* tcv) :
	TrackView(gt, tcv),
	m_trackLabel(nullptr)
{
	// drag'n'drop onto a group row makes no sense; clips can't be
	// created here (GroupTrack::createClip returns nullptr and the
	// content widget guards against it)
	setAcceptDrops(false);

	m_trackLabel = new TrackLabelButton(this, getTrackSettingsWidget());
	m_trackLabel->show();

	auto masterLayout = new QVBoxLayout(getTrackSettingsWidget());
	masterLayout->setContentsMargins(0, 1, 0, 0);
	auto layout = new QHBoxLayout();
	layout->setContentsMargins(0, 0, 0, 0);
	layout->addWidget(m_trackLabel);
	layout->addSpacing(4);
	masterLayout->addLayout(layout);
	masterLayout->addSpacerItem(new QSpacerItem(0, 0, QSizePolicy::Minimum, QSizePolicy::Expanding));

	connect(m_trackLabel, SIGNAL(clicked(bool)),
			this, SLOT(clickedTrackLabel()));
	setModel(gt);
	updateIcon();
}



void GroupTrackView::update()
{
	updateIcon();
	TrackView::update();
}



void GroupTrackView::updateIcon()
{
	if (m_trackLabel && model())
	{
		m_trackLabel->setIcon(embed::getIconPixmap(
			model()->groupCollapsed() ? "folder" : "folder_opened"));
	}
}



void GroupTrackView::clickedTrackLabel()
{
	auto gt = model();
	if (!gt)
	{
		return;
	}
	gt->addJournalCheckPoint();
	gt->setGroupCollapsed(!gt->groupCollapsed());
	if (auto tcv = trackContainerView())
	{
		tcv->applyGroupVisibility();
	}
	if (auto song = Engine::getSong())
	{
		song->setModified();
	}
	updateIcon();
}



} // namespace lmms::gui
