// <copyright file="WorkshopRestockTaskUserControlModel.cs" company="MaaAssistantArknights">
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
using System.Linq;
using MaaWpfGui.Configuration.Single.MaaTask;
using MaaWpfGui.Constants;
using MaaWpfGui.Helper;
using MaaWpfGui.Services;
using MaaWpfGui.Utilities.ValueType;
using Newtonsoft.Json.Linq;
using static MaaWpfGui.Main.AsstProxy;

namespace MaaWpfGui.ViewModels.UserControl.TaskQueue;

public class WorkshopRestockTaskUserControlModel : TaskSettingsViewModel
{
    private const string Prefix = "TaskQueue.WorkshopRestock.";

    private string _itemId = string.Empty;
    private int _trigger;
    private int _target;
    private int _reserve;

    private WorkshopRestockTaskUserControlModel()
    {
        LocalizationHelper.LanguageChanged += () =>
        {
            Orders.RefreshLocalization();
            NotifyOfPropertyChange(nameof(Materials));
        };
    }

    public static WorkshopRestockTaskUserControlModel Instance { get; } = new();

    public LocalizedObservableList<int> Orders { get; } = new(
        (0, Prefix + "Ratio"),
        (1, Prefix + "Gap"),
        (2, Prefix + "High"),
        (3, Prefix + "Low"));

    public WorkshopRestockTask Settings => GetTaskConfig<WorkshopRestockTask>();

    public string Queue
    {
        get => string.Join(" → ", Settings.Operators);
        set
        {
            var names = value.Split(['→', '>', ',', '，', '、', ' ', '\n', '\r'], StringSplitOptions.TrimEntries | StringSplitOptions.RemoveEmptyEntries).Distinct().ToList();
            SetTaskConfig<WorkshopRestockTask>(t => t.Operators.SequenceEqual(names), t => t.Operators = names);
        }
    }

    public int GoldTarget
    {
        get => Settings.GoldTarget;
        set
        {
            if (SetTaskConfig<WorkshopRestockTask>(t => t.GoldTarget == value, t => t.GoldTarget = value))
            {
                LoadLevel();
                NotifyOfPropertyChange(nameof(Summary));
            }
        }
    }

    public IEnumerable<KeyValuePair<string, string>> Materials => ItemListHelper.ArkItems
        .Where(item => IsEliteItem(item.Key))
        .OrderByDescending(item => item.Value.Rarity)
        .ThenBy(item => item.Key, StringComparer.Ordinal)
        .Select(item => KeyValuePair.Create(item.Key, item.Value.Name));

    public string ItemId
    {
        get => _itemId;
        set
        {
            if (!string.IsNullOrEmpty(value) && SetAndNotify(ref _itemId, value))
            {
                LoadLevel();
            }
        }
    }

    public int Trigger { get => _trigger; set => SetAndNotify(ref _trigger, value); }

    public int Target { get => _target; set => SetAndNotify(ref _target, value); }

    public int Reserve { get => _reserve; set => SetAndNotify(ref _reserve, value); }

    public string Summary
    {
        get
        {
            var task = Settings;
            var levels = Preset(task.GoldTarget);
            foreach (var pair in task.Levels)
            {
                levels[pair.Key] = pair.Value;
            }

            return string.Join("\n", levels.Where(p => p.Value.Target > 0 || task.Levels.ContainsKey(p.Key))
                .OrderByDescending(p => ItemListHelper.ArkItems.GetValueOrDefault(p.Key)?.Rarity)
                .ThenBy(p => p.Key, StringComparer.Ordinal)
                .Select(p => $"{ItemListHelper.ArkItems.GetValueOrDefault(p.Key)?.Name ?? p.Key}   {p.Value.Trigger} → {p.Value.Target}   /   {p.Value.Reserve}"));
        }
    }

    public void SaveLevel()
    {
        if (!IsEliteItem(ItemId) || Trigger > Target || (Target > 0 && (Trigger == 0 || ItemListHelper.ArkItems[ItemId].Formula is not { Count: > 0 })))
        {
            GrowlHelper.Warning(LocalizationHelper.GetString(Prefix + "Invalid"));
            return;
        }

        var levels = new Dictionary<string, WorkshopRestockTask.Level>(Settings.Levels)
        {
            [ItemId] = new(Trigger, Target, Reserve),
        };
        SetTaskConfig<WorkshopRestockTask>(_ => false, task => task.Levels = levels);
        NotifyOfPropertyChange(nameof(Summary));
    }

    public void ResetLevel()
    {
        var levels = new Dictionary<string, WorkshopRestockTask.Level>(Settings.Levels);
        if (levels.Remove(ItemId))
        {
            SetTaskConfig<WorkshopRestockTask>(_ => false, task => task.Levels = levels);
            NotifyOfPropertyChange(nameof(Summary));
        }

        LoadLevel();
    }

    public override void RefreshUI(BaseTask baseTask)
    {
        if (baseTask is WorkshopRestockTask)
        {
            Refresh();
            ItemId = Materials.FirstOrDefault().Key ?? string.Empty;
            LoadLevel();
        }
    }

    public override (bool? IsSuccess, IEnumerable<int> TaskId) SerializeTask(BaseTask? baseTask, int? taskId = null)
    {
        if (baseTask is not WorkshopRestockTask task || taskId > 0)
        {
            return (null, []);
        }

        if ((!task.Deer && task.Operators.Count == 0) || task.Operators.Contains("九色鹿") || (task.GoldTarget == 0 && task.Levels.Count == 0))
        {
            Instances.TaskQueueViewModel.AddLog(LocalizationHelper.GetString(Prefix + "Invalid"), UiLogColor.Error);
            return (false, []);
        }

        var levels = task.Levels.ToDictionary(p => p.Key, p => new { trigger = p.Value.Trigger, target = p.Value.Target, reserve = p.Value.Reserve });
        var payload = JObject.FromObject(new
        {
            gold_target = task.GoldTarget,
            order = task.Order,
            dry_run = task.DryRun,
            limit = task.Limit,
            lmd_reserve = task.LmdReserve,
            operators = task.Operators,
            deer = task.Deer,
            white = task.White,
            green = task.Green,
            carbon = task.Carbon,
            filler_reserve = task.FillerReserve,
            levels,
        });

        var (ok, id) = Instances.AsstProxy.AsstAppendTaskWithEncoding(TaskType.WorkshopRestock, (AsstTaskType.WorkshopRestock, payload));
        return (ok, id > 0 ? [id] : []);
    }

    private static bool IsEliteItem(string id) => id.Length == 5 && (id.StartsWith("30", StringComparison.Ordinal) || id.StartsWith("31", StringComparison.Ordinal))
        && ItemListHelper.ArkItems.TryGetValue(id, out var item) && item.ClassifyType == "MATERIAL";

    private static Dictionary<string, WorkshopRestockTask.Level> Preset(int count)
    {
        var result = new Dictionary<string, WorkshopRestockTask.Level>();
        foreach (var (id, item) in ItemListHelper.ArkItems)
        {
            if (!IsEliteItem(id) || item.Rarity != 4 || item.Formula == null)
            {
                continue;
            }

            result[id] = new(count, count, 0);
            foreach (var (input, quantity) in item.Formula)
            {
                if (ItemListHelper.ArkItems.GetValueOrDefault(input)?.Rarity == 3)
                {
                    int target = Math.Max(result.GetValueOrDefault(input)?.Target ?? 0, quantity * count);
                    result[input] = new(target, target, 0);
                }
            }
        }

        return result;
    }

    private void LoadLevel()
    {
        var level = Settings.Levels.GetValueOrDefault(ItemId) ?? Preset(GoldTarget).GetValueOrDefault(ItemId) ?? new(0, 0, 0);
        Trigger = level.Trigger;
        Target = level.Target;
        Reserve = level.Reserve;
    }
}
