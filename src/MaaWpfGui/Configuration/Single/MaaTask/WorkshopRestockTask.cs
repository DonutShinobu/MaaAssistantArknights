// <copyright file="WorkshopRestockTask.cs" company="MaaAssistantArknights">
// Part of the MaaWpfGui project, maintained by the MaaAssistantArknights team (Maa Team)
// Copyright (C) 2021-2026 MaaAssistantArknights Contributors
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU Affero General Public License v3.0 only as published by
// the Free Software Foundation, either version 3 of the License, or
// any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY
// </copyright>

#nullable enable

using System.Collections.Generic;
using static MaaWpfGui.Main.AsstProxy;

namespace MaaWpfGui.Configuration.Single.MaaTask;

public class WorkshopRestockTask : BaseTask
{
    public WorkshopRestockTask()
    {
        TaskType = TaskType.WorkshopRestock;
        IsEnable = false;
    }

    public bool DryRun { get; set; } = true;

    public int GoldTarget { get; set; } = 10;

    public int Order { get; set; }

    public int Limit { get; set; } = 60;

    public int LmdReserve { get; set; }

    public List<string> Operators { get; set; } = ["年"];

    public bool Deer { get; set; }

    public bool White { get; set; } = true;

    public bool Green { get; set; } = true;

    public bool Carbon { get; set; } = true;

    public int FillerReserve { get; set; } = 30;

    public Dictionary<string, Level> Levels { get; set; } = [];

    public record Level(int Trigger, int Target, int Reserve);
}
