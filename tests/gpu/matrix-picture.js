// The native counterpart to the opaque shared control and procedural chain.
const matrixOutput = new Screen();
const matrixChecker = Picture.native("native:source", [],
  {width: matrixWidth, height: matrixHeight, seed: 0xff000049});
const matrixSolid = Picture.native("native:solid", [],
  {width: matrixWidth, height: matrixHeight, color: 0x15213cff});
const matrixFade = Picture.native("native:crossfade", [matrixChecker, matrixSolid],
  {progress: time => Math.min(time, 1)});
const matrixBright = Picture.native("native:brightness", [matrixFade], {amount: .125});
const matrixContrast = Picture.native("native:contrast", [matrixBright], {amount: 1.25});
const matrixChain = Picture.native("native:brightness", [matrixContrast], {amount: -.25});
function matrixFrame(seconds) {
    (matrixSingle ? matrixSolid : matrixChain).render(matrixOutput, seconds);
}
