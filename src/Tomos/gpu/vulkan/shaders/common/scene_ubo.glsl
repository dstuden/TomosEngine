// Must stay in sync with Tomos::TSceneUBO (TVkPass.hh).

mat4  viewProj;
mat4  view;
mat4  viewInv;
mat4  projInv;
vec4  cameraPosNear;
vec4  screenFar;
uvec4 clusterGrid;
uvec4 debug;
vec4  ambient;
float time;
float _padTime0;
float _padTime1;
float _padTime2;
vec4  blobGrid;
