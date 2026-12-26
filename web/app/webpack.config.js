// Application shell (docs/ui/APP_SHELL.md): the web configuration (webpack.web.js) with its own
// entry and template. It serves the build output of every WASM module at the URL its editor
// loads it from:
//
//   /kernel/         BENDCORE_KERNEL_WASM_DIR    (bendcore_kernel_wasm)
//   /modeling/       BENDCORE_MODELING_WASM_DIR  (bendcore_modeling_wasm)
//   /assembly-wasm/  BENDCORE_ASSEMBLY_WASM_DIR  (bendcore_assembly_wasm)
//   /drawing-wasm/   BENDCORE_DRAWING_WASM_DIR   (bendcore_drawing_wasm, with the font)
//
// The default of each is <repository>/build-wasm-all/wasm_<module> (one emcmake build of all
// four targets, docs/ui/APP_SHELL.md). The builds with pthreads are served under the same URLs
// with the suffix -mt (/kernel-mt/, ...; BENDCORE_<MODULE>_WASM_MT_DIR, default
// build-wasm-mt/wasm_<module>); every response carries COOP/COEP (webpack.web.js).
//
//   npx webpack serve --config web/app/webpack.config.js
const path = require('path');
const HtmlWebpackPlugin = require('html-webpack-plugin');
const MiniCssExtractPlugin = require('mini-css-extract-plugin');
const base = require('../../webpack.web.js');
const { threadedStatic } = require('../wasm-threads.config.js');
const { workerEntry, workerFileName, workerOptimization } = require('../wasm-worker.config.js');

const root = path.resolve(__dirname, '../..');
const dir = (env, name) => path.resolve(process.env[env] || path.join(root, 'build-wasm-all', name));
const isProduction = process.env.NODE_ENV === 'production';

// ts-loader must keep import() as is: the module glue is loaded at run time (webpackIgnore),
// and the commonjs module setting of tsconfig.json would turn it into require().
const rules = base.module.rules.map((rule) =>
  String(rule.test) === String(/\.tsx?$/)
    ? { ...rule, use: { ...rule.use, options: { ...rule.use.options, compilerOptions: { module: 'esnext' } } } }
    : rule,
);

module.exports = {
  ...base,
  context: root,
  // icons: the icon catalog (web/icons) as /icons.html, for its Playwright picture.
  entry: { app: './src/ui/app/appEntry.tsx', icons: './src/ui/app/iconCatalogEntry.tsx', 'wasm-worker': workerEntry },
  output: { ...base.output, filename: workerFileName(base.output.filename), path: path.join(root, 'dist/app') },
  module: { ...base.module, rules },
  optimization: workerOptimization(base.optimization),
  devServer: {
    ...base.devServer,
    port: Number(process.env.PORT || 3200),
    host: '127.0.0.1',
    hot: false,
    static: [
      { directory: dir('BENDCORE_KERNEL_WASM_DIR', 'wasm_kernel'), publicPath: '/kernel' },
      { directory: dir('BENDCORE_MODELING_WASM_DIR', 'wasm_modeling'), publicPath: '/modeling' },
      { directory: dir('BENDCORE_ASSEMBLY_WASM_DIR', 'wasm_assembly'), publicPath: '/assembly-wasm' },
      { directory: dir('BENDCORE_DRAWING_WASM_DIR', 'wasm_drawing'), publicPath: '/drawing-wasm' },
      // The builds with pthreads, when built (web/wasm-threads.config.js): /kernel-mt/ and so on.
      ...threadedStatic(['kernel', 'modeling', 'assembly', 'drawing']),
    ],
  },
  plugins: [
    new HtmlWebpackPlugin({ template: path.join(__dirname, 'index.html'), filename: 'index.html', chunks: ['app'] }),
    new HtmlWebpackPlugin({ template: path.join(__dirname, '../icons/index.html'), filename: 'icons.html', chunks: ['icons'] }),
    new MiniCssExtractPlugin({ filename: isProduction ? '[name].[contenthash].css' : '[name].css' }),
  ],
};
