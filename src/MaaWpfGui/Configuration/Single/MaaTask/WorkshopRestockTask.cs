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

using System;
using System.Collections.Generic;
using System.Text.Json.Serialization;
using static MaaWpfGui.Main.AsstProxy;

namespace MaaWpfGui.Configuration.Single.MaaTask;

public class WorkshopRestockTask : BaseTask, IJsonOnDeserialized
{
    public const int MaxPurpleMultiplier = 10;

    public WorkshopRestockTask()
    {
        TaskType = TaskType.WorkshopRestock;
        IsEnable = false;
    }

    public bool LinkPurple { get; set; } = true;

    public int PurpleMultiplier { get; set; } = 1;

    public Dictionary<int, Level> Tiers { get; set; } = new()
    {
        [4] = new(10, 0),
        [3] = new(0, 0),
        [2] = new(0, 0),
        [1] = new(0, 30),
        [0] = new(0, 30),
    };

    public int Order { get; set; } = 1;

    public List<string> Operators { get; set; } = ["年"];

    public Dictionary<string, List<int>> OperatorTiers { get; set; } = new() { ["年"] = [4, 3] };

    public bool Deer { get; set; }

    public bool White { get; set; } = true;

    public bool Green { get; set; } = true;

    public bool Carbon { get; set; } = true;

    public Dictionary<string, Adjustment> Levels { get; set; } = [];

    // 仅用于迁移旧版任务。旧版单项中的额外字段由 System.Text.Json 忽略。
    [JsonPropertyName("DryRun")]
    [JsonIgnore(Condition = JsonIgnoreCondition.WhenWritingNull)]
    public bool? LegacyDryRun { get; set; }

    public int? GoldTarget { get; set; }

    public int? FillerReserve { get; set; }

    public void OnDeserialized()
    {
        // 原来只预览的任务必须由用户重新勾选后才实际加工。
        if (LegacyDryRun == true)
        {
            IsEnable = false;
        }

        LegacyDryRun = null;
        PurpleMultiplier = Math.Clamp(PurpleMultiplier, 1, MaxPurpleMultiplier);
        if (Order == 0)
        {
            Order = 1;
        }

        if (GoldTarget == null && FillerReserve == null)
        {
            return;
        }

        Tiers[4] = new(GoldTarget ?? 10, 0);
        int floor = FillerReserve ?? 30;
        Tiers[0] = new(0, floor);
        Tiers[1] = new(0, floor);
        OperatorTiers = [];

        // 旧版白绿垫料共用下限，较低的单项值不能降低已生效的保护。
        foreach (var (id, level) in Levels)
        {
            if (Deer && id is ['3', '0', '0', >= '1' and <= '6', var rank] &&
                ((White && rank == '1') || (Green && rank == '2')) && level.Reserve < floor)
            {
                Levels[id] = level with { Reserve = floor };
            }
        }

        GoldTarget = null;
        FillerReserve = null;
    }

    public record Level(int Target, int Reserve);

    public record Adjustment(int? Target = null, int? Reserve = null);
}
