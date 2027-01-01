// <copyright file="GitHubUpdateHelper.Workshop.cs" company="MaaAssistantArknights">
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
using System.IO;
using System.Linq;
using System.Security.Cryptography;
using System.Text.RegularExpressions;
using System.Threading;
using System.Threading.Tasks;
using MaaWpfGui.Constants;
using Newtonsoft.Json.Linq;
using Semver;
using static MaaWpfGui.Models.UpdateCredentialModel;
using static MaaWpfGui.ViewModels.Dialogs.VersionUpdateDialogViewModel;

namespace MaaWpfGui.Helper;

public static partial class GitHubUpdateHelper
{
    // Program updates and repairs share one source. The resource updater uses RequestAsync independently.
    internal static async Task<(JObject? Release, JObject? Asset, CheckUpdateRetT Ret)> GetWorkshopReleaseAsync(UpdateCredentialRequest? request)
    {
        try
        {
            JObject? release;
            if (request is { } check)
            {
                var api = $"{MaaUrls.GitHubApi}/repos/{MaaUrls.WorkshopRepository}/releases/latest";
                var (data, ret) = await RequestAsync(api, check, cacheManifest: true).ConfigureAwait(false);
                if (ret != CheckUpdateRetT.OK)
                {
                    return (null, null, ret);
                }

                release = data;
            }
            else
            {
                // GitHub's anonymous REST quota is shared by all users on the same public IP.
                var manifest = new Uri($"{MaaUrls.WorkshopReleases}/latest/download/workshop.json");
                using var response = await Instances.HttpService.GetAsync(manifest).ConfigureAwait(false);
                if (!response.IsSuccessStatusCode)
                {
                    return (null, null, CheckUpdateRetT.NetworkError);
                }

                release = JObject.Parse(await response.Content.ReadAsStringAsync().ConfigureAwait(false));
            }

            var asset = SelectWorkshopAsset(release);
            return asset is null ? (null, null, CheckUpdateRetT.FailedToGetInfo) : (release, asset, CheckUpdateRetT.OK);
        }
        catch (OperationCanceledException) when (request?.CancellationToken.IsCancellationRequested == true)
        {
            return (null, null, CheckUpdateRetT.NoNeedToUpdate);
        }
        catch (Exception ex)
        {
            _logger.Warning("Failed to read Workshop release: {ExceptionType}", ex.GetType().Name);
            return (null, null, CheckUpdateRetT.NetworkError);
        }
    }

    internal static JObject? SelectWorkshopAsset(JObject? release)
    {
        if (release?["draft"]?.Type != JTokenType.Boolean || release.Value<bool>("draft") ||
            release["prerelease"]?.Type != JTokenType.Boolean || release.Value<bool>("prerelease") ||
            release["tag_name"]?.Value<string>() is not { } tag ||
            !Regex.IsMatch(tag, @"\Av[0-9]+\.[0-9]+\.[0-9]+-workshop\.[1-9][0-9]*\z") ||
            !SemVersion.TryParse(tag, SemVersionStyles.AllowLowerV, out _) ||
            release["html_url"]?.Value<string>() != $"{MaaUrls.WorkshopReleases}/tag/{tag}" ||
            release["assets"] is not JArray assets)
        {
            return null;
        }

        var file = $"MAA-{tag}-win-x64.zip";
        var matches = assets.OfType<JObject>().Where(a => a["name"]?.Value<string>() == file).Take(2).ToList();
        if (matches.Count != 1)
        {
            return null;
        }

        var asset = matches[0];
        if (asset["state"]?.Value<string>() != "uploaded" || asset.Value<long>("size") <= 0 ||
            !Regex.IsMatch(asset["digest"]?.Value<string>() ?? string.Empty, @"\Asha256:[0-9a-fA-F]{64}\z") ||
            GetBrowserDownloadUrl(asset) != $"{MaaUrls.WorkshopReleases}/download/{tag}/{file}" ||
            asset.Value<long>("id") <= 0 || asset["url"]?.Value<string>() != $"{MaaUrls.GitHubApi}/repos/{MaaUrls.WorkshopRepository}/releases/assets/{asset["id"]}")
        {
            return null;
        }

        return asset;
    }

    internal static async Task<bool> VerifyWorkshopPackageAsync(string path, JObject asset, CancellationToken token)
    {
        await using var file = File.OpenRead(path);
        if (file.Length != asset.Value<long>("size"))
        {
            return false;
        }

        var hash = await SHA256.HashDataAsync(file, token).ConfigureAwait(false);
        return string.Equals($"sha256:{Convert.ToHexString(hash)}", asset.Value<string>("digest"), StringComparison.OrdinalIgnoreCase);
    }
}
