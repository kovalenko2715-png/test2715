import { REPO_URL } from './releases';

/** Docs live in the repository for now; every link points at main on GitHub. */
export const doc = (path: string) => `${REPO_URL}/blob/main/${path}`;

export const LINKS = {
    github: REPO_URL,
    issues: `${REPO_URL}/issues`,
    contributing: doc('CONTRIBUTING.md'),
    agents: doc('AGENTS.md'),
    license: doc('LICENSE'),
    notice: doc('NOTICE.md'),
    readme: `${REPO_URL}#readme`,
    gettingStarted: `${REPO_URL}#getting-started`,
    features: doc('docs/features.md'),
    shipping: doc('docs/shipping.md'),
    luaApi: doc('docs/mcp/guide/lua-api.md'),
    cpp: doc('docs/mcp/guide/cpp-scripting.md'),
    glossary: doc('docs/unity-glossary.md'),
    mcp: doc('docs/mcp/README.md'),
    mcpTools: doc('docs/mcp/TOOLS.md'),
    mcpCli: doc('docs/mcp/cli.md'),
    shortcuts: doc('docs/editor/keyboard-shortcuts.md'),
    animator: doc('docs/animator.md'),
    titleDesigner: doc('docs/editor/title-designer.md'),
    sprites: doc('docs/sprites.md'),
    htmlUi: doc('docs/mcp/guide/html-ui.md'),
    doriax: 'https://github.com/doriaxengine/doriax',
    sokol: 'https://github.com/floooh/sokol',
    namespace: 'https://namespace.so',
    // .github/FUNDING.yml: the repository's own Sponsor button.
    sponsor: 'https://github.com/sponsors/Arakuma-Studio',
};
