/// <reference types="vitest/config" />
import react from '@vitejs/plugin-react';
import { resolve } from 'node:path';
import { defineConfig, type Plugin } from 'vite';

// The hero's heading face: preloading it saves a font swap on the first paint of every page.
function preloadHeadingFont(): Plugin {
    return {
        name: 'jasperengine:preload-heading-font',
        apply: 'build',
        transformIndexHtml: {
            order: 'post',
            handler(_html, ctx) {
                const font = Object.keys(ctx.bundle ?? {}).find((f) =>
                    /mona-sans-latin-wdth-normal[^/]*\.woff2$/.test(f),
                );
                if (!font) return [];
                return [
                    {
                        tag: 'link',
                        attrs: { rel: 'preload', as: 'font', type: 'font/woff2', href: `/${font}`, crossorigin: '' },
                        injectTo: 'head-prepend',
                    },
                ];
            },
        },
    };
}

export default defineConfig(({ isSsrBuild }) => ({
    base: '/',
    plugins: [react(), preloadHeadingFont()],
    build: {
        target: 'es2022',
        copyPublicDir: !isSsrBuild,
        assetsInlineLimit: 2048,
        rollupOptions: isSsrBuild
            ? undefined
            : {
                  input: {
                      main: resolve(import.meta.dirname, 'index.html'),
                      download: resolve(import.meta.dirname, 'download/index.html'),
                      'main-es': resolve(import.meta.dirname, 'es/index.html'),
                      'download-es': resolve(import.meta.dirname, 'es/download/index.html'),
                      notfound: resolve(import.meta.dirname, '404.html'),
                  },
              },
    },
    test: {
        environment: 'node',
        include: ['src/**/*.test.ts', 'src/**/*.test.tsx'],
    },
}));
