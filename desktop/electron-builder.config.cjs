// electron-builder configuration: the "build" section of package.json, plus where the updater looks for new
// versions (publish -> app-update.yml in the app, latest*.yml next to the installers).
// The GitHub repository comes from GITHUB_REPOSITORY (set by GitHub Actions), AMBI_GITHUB_REPO=owner/repo, or the
// "origin" remote. Without any, the build carries no update source and its updater stays off.
const { execSync } = require('node:child_process');
const pkg = require('./package.json');

function repository() {
  const env = process.env.GITHUB_REPOSITORY || process.env.AMBI_GITHUB_REPO;
  if (env) return env;
  try {
    const url = execSync('git remote get-url origin', { cwd: __dirname, stdio: ['ignore', 'pipe', 'ignore'] }).toString().trim();
    return /github\.com[:/]([^/]+\/[^/]+?)(\.git)?$/.exec(url)?.[1] ?? null;
  } catch { return null; }
}

const repo = repository();
if (!repo) console.warn('  • no GitHub repository (GITHUB_REPOSITORY, AMBI_GITHUB_REPO or git remote origin): this build will not update itself');
const [owner, name] = repo ? repo.split('/') : [];

module.exports = {
  ...pkg.build,
  publish: repo ? [{ provider: 'github', owner, repo: name, releaseType: 'release' }] : null,
};
