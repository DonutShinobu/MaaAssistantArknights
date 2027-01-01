// <copyright file="VersionUpdateDialogViewModel.Workshop.cs" company="MaaAssistantArknights">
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

using System.IO;
using System.Threading;
using System.Threading.Tasks;
using MaaWpfGui.Helper;
using MaaWpfGui.Services.Web;
using MaaWpfGui.ViewModels.UI;
using Newtonsoft.Json.Linq;

namespace MaaWpfGui.ViewModels.Dialogs;

public partial class VersionUpdateDialogViewModel
{
    // Only program updates use the fork. ResourceUpdater still honors the configured resource source.
    private async Task<(CheckUpdateRetT Ret, AppUpdateSource? Source)> CheckWorkshopUpdateAsync()
    {
        _githubUpdateRequest = null;
        if (IsDebugVersion())
        {
            return (CheckUpdateRetT.NoNeedToUpdateDebugVersion, null);
        }

        var request = await SettingsViewModel.VersionUpdateSettings.GitHubCredential.BeginCheckAsync();
        var (release, asset, ret) = await GitHubUpdateHelper.GetWorkshopReleaseAsync(request);
        if (release is null || asset is null)
        {
            return (ret, null);
        }

        var version = release["tag_name"]!.ToString();
        if (!NeedToUpdate(version))
        {
            return (CheckUpdateRetT.AlreadyLatest, null);
        }

        _latestVersion = version;
        _latestJson = release;
        _assetsObject = asset;
        _requiresFullPackageConfirmation = true;
        _githubUpdateRequest = request;
        return (CheckUpdateRetT.OK, AppUpdateSource.GitHub);
    }

    // Repairs also require an authenticated or public Workshop manifest, even for a same-version install.
    private async Task<IntegrityRepairResult> RunWorkshopIntegrityRepairAsync(bool askRestartOnSuccess)
    {
        _logger.Information("Starting integrity repair");

        OutputDownloadProgress(
            LocalizationHelper.GetString("VersionUpdate.IntegrityRepair.FullPackageNotice") + "\n" + LocalizationHelper.GetString("VersionUpdate.IntegrityRepair.Downloading"),
            downloading: false);

        // 后续需要弹窗询问重启，保持 UI 上下文，不使用 ConfigureAwait(false)
        var request = await SettingsViewModel.VersionUpdateSettings.GitHubCredential.BeginCheckAsync();
        var (_, asset, ret) = await GitHubUpdateHelper.GetWorkshopReleaseAsync(request);
        if (ret == CheckUpdateRetT.NoNeedToUpdate)
        {
            return IntegrityRepairResult.Canceled;
        }

        if (asset is null)
        {
            FailIntegrityRepair("Integrity repair: no Workshop package available");
            return IntegrityRepairResult.Failed;
        }

        string plannedPackagePath = GetPlannedUpdatePackagePath(asset["name"]!.ToString());
        if (!ConfirmFullPackageUpdate(plannedPackagePath))
        {
            _logger.Information("Integrity repair full package application canceled by user: {PackagePath}", plannedPackagePath);

            // 反馈走任务队列的下载日志，与更新包下载失败的提示通道一致
            OutputDownloadProgress(LocalizationHelper.GetString("VersionUpdate.IntegrityRepair.Canceled"), downloading: false);
            return IntegrityRepairResult.Canceled;
        }

        OutputDownloadProgress(LocalizationHelper.GetString("VersionUpdate.IntegrityRepair.Downloading"), downloading: true, globalSource: true);
        string? url = await GetGitHubAssetDownloadUrlAsync(asset, request);
        if (url is null || !(await DownloadGithubAssets(url, asset, request)).Success)
        {
            FailIntegrityRepair("Integrity repair download failed");
            return IntegrityRepairResult.Failed;
        }

        return await RegisterIntegrityRepairAsync(plannedPackagePath, "x64", askRestartOnSuccess);
    }

    private static async Task<HttpDownloadResult> VerifyWorkshopDownloadAsync(HttpDownloadResult result, JObject asset, CancellationToken cancellationToken)
    {
        if (!result.Success)
        {
            return result;
        }

        var path = GetPlannedUpdatePackagePath(asset["name"]!.ToString());
        if (await GitHubUpdateHelper.VerifyWorkshopPackageAsync(path, asset, cancellationToken).ConfigureAwait(false))
        {
            return result;
        }

        _logger.Error("Workshop package size or SHA-256 mismatch");
        File.Delete(path);
        return new(false);
    }
}
