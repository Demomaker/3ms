/*
 * GroupTrackView.h - declaration of class GroupTrackView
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

#ifndef LMMS_GUI_GROUP_TRACK_VIEW_H
#define LMMS_GUI_GROUP_TRACK_VIEW_H

#include "GroupTrack.h"
#include "TrackView.h"

namespace lmms
{

namespace gui
{

class TrackLabelButton;


class GroupTrackView : public TrackView
{
	Q_OBJECT
public:
	GroupTrackView(GroupTrack* track, TrackContainerView* tcv);
	~GroupTrackView() override = default;

	GroupTrack* model()
	{
		return castModel<GroupTrack>();
	}

	const GroupTrack* model() const
	{
		return castModel<GroupTrack>();
	}

	void update() override;

private slots:
	void clickedTrackLabel();

private:
	void updateIcon();

	TrackLabelButton* m_trackLabel;

protected:
	QString nodeName() const override
	{
		return "GroupTrackView";
	}
} ;


} // namespace gui

} // namespace lmms

#endif // LMMS_GUI_GROUP_TRACK_VIEW_H
