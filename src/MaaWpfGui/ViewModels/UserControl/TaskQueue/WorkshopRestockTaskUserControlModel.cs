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
using System.Collections.ObjectModel;
using System.Linq;
using MaaWpfGui.Configuration.Single.MaaTask;
using MaaWpfGui.Constants;
using MaaWpfGui.Helper;
using MaaWpfGui.Models;
using MaaWpfGui.Services;
using MaaWpfGui.Utilities.ValueType;
using MaaWpfGui.ViewModels.UI;
using Newtonsoft.Json.Linq;
using Stylet;
using static MaaWpfGui.Configuration.Single.MaaTask.WorkshopRestockTask;
using static MaaWpfGui.Main.AsstProxy;

namespace MaaWpfGui.ViewModels.UserControl.TaskQueue;

public class WorkshopRestockTaskUserControlModel : TaskSettingsViewModel
{
    private const string Prefix = "TaskQueue.WorkshopRestock.";
    private static readonly string[] TierKeys = ["WhiteTier", "GreenTier", "BlueTier", "PurpleTier", "GoldTier"];

    private WorkshopRestockTaskUserControlModel()
    {
        for (int i = 1; i <= MaxPurpleMultiplier; ++i)
        {
            PurpleMultipliers.Add(i, i.ToString());
        }

        LocalizationHelper.LanguageChanged += () =>
        {
            Orders.RefreshLocalization();
            PurpleMultipliers.RefreshLocalization();
            RefreshNames();
        };
        SettingsViewModel.GuiSettings.OperNameLanguageChanged += RefreshNames;
        Queue.CollectionChanged += (_, _) => SaveQueue();
    }

    public static WorkshopRestockTaskUserControlModel Instance { get; } = new();

    public LocalizedObservableList<int> Orders { get; } = new(
        (1, Prefix + "Gap"),
        (2, Prefix + "High"),
        (3, Prefix + "Low"));

    public WorkshopRestockTask Settings => GetTaskConfig<WorkshopRestockTask>();

    public IReadOnlyList<StockRow> Groups { get; private set => SetAndNotify(ref field, value); } = [];

    public ObservableCollection<OperatorRow> Queue { get; } = [];

    public List<GenericCombinedData<string>> OperatorNames => [.. DataHelper.Operators.Values
        .Where(oper => !string.IsNullOrWhiteSpace(oper.Name) && oper.Name != "九色鹿")
        .DistinctBy(oper => oper.Name)
        .OrderByDescending(oper => oper.Rarity)
        .ThenBy(oper => oper.Name, StringComparer.CurrentCultureIgnoreCase)
        .Select(oper => new GenericCombinedData<string>(DataHelper.GetLocalizedCharacterName(oper) ?? oper.Name!, oper.Name!))];

    public string? OperSelect { get; set => SetAndNotify(ref field, value); }

    public bool LinkPurple
    {
        get => Settings.LinkPurple;
        set
        {
            if (SetTaskConfig<WorkshopRestockTask>(t => t.LinkPurple == value, t => t.LinkPurple = value))
            {
                RefreshLevels(Settings);
            }
        }
    }

    public LocalizedObservableList<int> PurpleMultipliers { get; } = new();

    public int PurpleMultiplier
    {
        get => Settings.PurpleMultiplier;
        set
        {
            if (value is >= 1 and <= MaxPurpleMultiplier && SetTaskConfig<WorkshopRestockTask>(t => t.PurpleMultiplier == value, t => t.PurpleMultiplier = value))
            {
                RefreshLevels(Settings);
            }
        }
    }

    public void AddOperator()
    {
        if (string.IsNullOrEmpty(OperSelect) || OperSelect == "九色鹿" || Queue.Any(row => row.Name == OperSelect))
        {
            return;
        }

        Queue.Add(new OperatorRow(OperSelect, OperSelect == "年" ? [4, 3] : [4, 3, 2, 1], SaveQueue));
        OperSelect = null;
    }

    public void RemoveOperator(OperatorRow row) => Queue.Remove(row);

    public void ResetLevel(StockRow row)
    {
        var levels = new Dictionary<string, Adjustment>(Settings.Levels);
        if (levels.Remove(row.Id))
        {
            Settings.Levels = levels;
            RefreshLevels(Settings);
        }
    }

    public override void RefreshUI(BaseTask baseTask)
    {
        if (baseTask is not WorkshopRestockTask task)
        {
            return;
        }

        IsRefreshingUI = true;
        try
        {
            OperSelect = null;
            Queue.Clear();
            foreach (var name in task.Operators)
            {
                Queue.Add(new OperatorRow(name, task.OperatorTiers.GetValueOrDefault(name) ?? [4, 3, 2, 1], SaveQueue));
            }

            var items = Materials().ToList();
            Groups = [.. Enumerable.Range(0, 5).Reverse().Select(tier => new StockRow(this, tier, string.Empty, tier > 0)
            {
                Items = [.. items.Where(p => p.Value.Rarity == tier)
                    .OrderBy(p => p.Key, StringComparer.Ordinal)
                    .Select(p => new StockRow(this, tier, p.Key, p.Value.Formula is { Count: > 0 }))],
            })];
            RefreshLevels(task);
            Refresh();
        }
        finally
        {
            IsRefreshingUI = false;
        }
    }

    public override (bool? IsSuccess, IEnumerable<int> TaskId) SerializeTask(BaseTask? baseTask, int? taskId = null)
    {
        if (baseTask is not WorkshopRestockTask task || taskId > 0)
        {
            return (null, []);
        }

        var payload = BuildPayload(task);
        if (payload == null)
        {
            Instances.TaskQueueViewModel.AddLog(LocalizationHelper.GetString(Prefix + "Invalid"), UiLogColor.Error);
            return (false, []);
        }

        var (ok, id) = Instances.AsstProxy.AsstAppendTaskWithEncoding(TaskType.WorkshopRestock, (AsstTaskType.WorkshopRestock, payload));
        return (ok, id > 0 ? [id] : []);
    }

    internal static JObject? BuildPayload(WorkshopRestockTask task)
    {
        var levels = ResolveLevels(task);
        var operators = task.Operators.Select(name => new { name, tiers = task.OperatorTiers.GetValueOrDefault(name) ?? [4, 3, 2, 1] }).ToList();
        if ((!task.Deer && !operators.Any(op => op.tiers.Count > 0)) || task.Operators.Contains("九色鹿") ||
            !levels.Values.Any(level => level.Target > 0) || task.Levels.Keys.Any(id => !levels.ContainsKey(id)))
        {
            return null;
        }

        return JObject.FromObject(new
        {
            order = task.Order,
            dry_run = false,
            operators,
            deer = task.Deer,
            white = task.White,
            green = task.Green,
            carbon = task.Carbon,

            // 单项最低水位已包含垫刀保护，旧版全局下限不再额外叠加。
            filler_reserve = 0,
            levels = levels.ToDictionary(p => p.Key, p => new { target = p.Value.Target, reserve = p.Value.Reserve }),
        });
    }

    private static IEnumerable<KeyValuePair<string, ArkItem>> Materials() => ItemListHelper.ArkItems
        .Where(p => p.Key.Length == 5 && (p.Key.StartsWith("30", StringComparison.Ordinal) || p.Key.StartsWith("31", StringComparison.Ordinal))
            && p.Value.ClassifyType == "MATERIAL" && p.Value.Rarity is >= 0 and <= 4);

    // 单项修改仅覆盖被修改的列。金材料单项目标也参与紫材料的最大用量计算。
    private static Dictionary<string, Level> ResolveLevels(WorkshopRestockTask task)
    {
        var levels = new Dictionary<string, Level>();
        var linked = new Dictionary<string, long>();
        int goldTarget = task.Tiers.GetValueOrDefault(4)?.Target ?? 0;
        foreach (var (id, item) in Materials().OrderByDescending(p => p.Value.Rarity))
        {
            var group = task.Tiers.GetValueOrDefault(item.Rarity) ?? new Level(0, 0);
            var edit = task.Levels.GetValueOrDefault(id);

            int defaultTarget = group.Target;
            if (task.LinkPurple && item.Rarity == 3)
            {
                // 没有上位金配方时按金材料整级目标备一份，已有配方算出的零目标仍然生效。
                long required = linked.GetValueOrDefault(id, goldTarget);
                defaultTarget = (int)Math.Min(9999, required * task.PurpleMultiplier);
            }

            int target = item.Formula is { Count: > 0 } ? edit?.Target ?? defaultTarget : 0;
            levels[id] = new(target, edit?.Reserve ?? group.Reserve);
            if (!task.LinkPurple || item.Rarity != 4 || item.Formula == null)
            {
                continue;
            }

            foreach (var (input, quantity) in item.Formula)
            {
                if (ItemListHelper.ArkItems.GetValueOrDefault(input)?.Rarity == 3)
                {
                    linked[input] = Math.Max(linked.GetValueOrDefault(input), (long)quantity * target);
                }
            }
        }

        return levels;
    }

    private void RefreshNames()
    {
        NotifyOfPropertyChange(nameof(OperatorNames));
        foreach (var row in Queue)
        {
            row.RefreshName();
        }

        foreach (var group in Groups)
        {
            group.RefreshName();
            foreach (var row in group.Items)
            {
                row.RefreshName();
            }
        }
    }

    private void SaveQueue()
    {
        if (IsRefreshingUI)
        {
            return;
        }

        var task = Settings;
        task.Operators = [.. Queue.Select(row => row.Name)];
        task.OperatorTiers = Queue.ToDictionary(row => row.Name, row => row.Tiers.OrderDescending().ToList());
    }

    private void RefreshLevels(WorkshopRestockTask task)
    {
        var levels = ResolveLevels(task);
        foreach (var group in Groups)
        {
            group.Load(task.Tiers.GetValueOrDefault(group.Tier) ?? new Level(0, 0), false, group.Tier == 3 && task.LinkPurple);
            foreach (var row in group.Items)
            {
                row.Load(levels[row.Id], task.Levels.ContainsKey(row.Id));
            }
        }
    }

    private void EditLevel(StockRow row, int? target, int? reserve)
    {
        if (IsRefreshingUI)
        {
            return;
        }

        var task = Settings;
        if (row.Id.Length == 0)
        {
            task.Tiers = new(task.Tiers) { [row.Tier] = new(target ?? row.Target, reserve ?? row.Reserve) };
        }
        else
        {
            var previous = task.Levels.GetValueOrDefault(row.Id);
            task.Levels = new(task.Levels) { [row.Id] = new(target ?? previous?.Target, reserve ?? previous?.Reserve) };
        }

        RefreshLevels(task);
    }

    public sealed class StockRow(WorkshopRestockTaskUserControlModel owner, int tier, string id, bool craftable) : PropertyChangedBase
    {
        private Level _level = new(0, 0);

        public string Id { get; } = id;

        public int Tier { get; } = tier;

        public string Name => Id.Length == 0 ? LocalizationHelper.GetString(Prefix + TierKeys[Tier]) : ItemListHelper.GetItemName(Id) ?? Id;

        public bool Craftable { get; } = craftable;

        public int MaxTarget => Tier == 4 && Id.Length == 0 ? 999 : 9999;

        public bool Linked { get; private set => SetAndNotify(ref field, value); }

        public IReadOnlyList<StockRow> Items { get; init; } = [];

        public bool Custom { get; private set => SetAndNotify(ref field, value); }

        public int Target
        {
            get => _level.Target;
            set
            {
                if (Craftable && !Linked && value != Target)
                {
                    owner.EditLevel(this, value, null);
                }
            }
        }

        public int Reserve
        {
            get => _level.Reserve;
            set
            {
                if (value != Reserve)
                {
                    owner.EditLevel(this, null, value);
                }
            }
        }

        internal void RefreshName() => NotifyOfPropertyChange(nameof(Name));

        internal void Load(Level level, bool custom, bool linked = false)
        {
            Linked = linked;
            Custom = custom;
            if (_level != level)
            {
                _level = level;
                NotifyOfPropertyChange(nameof(Target));
                NotifyOfPropertyChange(nameof(Reserve));
            }
        }
    }

    public sealed class OperatorRow(string name, List<int> tiers, Action save) : PropertyChangedBase
    {
        public string Name { get; } = name;

        public string DisplayName => DataHelper.GetLocalizedCharacterName(Name) ?? Name;

        public HashSet<int> Tiers { get; } = [.. tiers];

        public bool Gold { get => Tiers.Contains(4); set => SetTier(4, value, nameof(Gold)); }

        public bool Purple { get => Tiers.Contains(3); set => SetTier(3, value, nameof(Purple)); }

        public bool Blue { get => Tiers.Contains(2); set => SetTier(2, value, nameof(Blue)); }

        public bool Green { get => Tiers.Contains(1); set => SetTier(1, value, nameof(Green)); }

        internal void RefreshName() => NotifyOfPropertyChange(nameof(DisplayName));

        private void SetTier(int tier, bool enabled, string property)
        {
            if (enabled ? Tiers.Add(tier) : Tiers.Remove(tier))
            {
                NotifyOfPropertyChange(property);
                save();
            }
        }
    }
}
