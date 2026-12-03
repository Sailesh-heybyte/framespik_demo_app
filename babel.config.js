module.exports = {
  presets: ['module:@react-native/babel-preset'],
  // Must stay last: it turns marked functions into UI-thread worklets.
  plugins: ['react-native-worklets/plugin'],
};
