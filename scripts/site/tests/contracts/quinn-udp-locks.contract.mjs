const patchedChecksum = 'af66907df18639dcf4db56ca65490cabc4b27a97dbadd96f2926cca73298f016';

export function isPatchedQuinnUdp(entries) {
  const [workspace, adminUi] = entries;
  if (!workspace || !adminUi || workspace.version !== adminUi.version
      || workspace.checksum !== adminUi.checksum) {
    return false;
  }
  const patch = /^0\.5\.(\d+)$/.exec(workspace.version);
  return Boolean(patch && Number(patch[1]) >= 16
    && (Number(patch[1]) !== 16 || workspace.checksum === patchedChecksum));
}

export default {
  post: (entries) => isPatchedQuinnUdp(entries)
    || 'both lockfiles must select the same patched quinn-udp release',
};
