#version 330 core

// ----------------------------------------------------------------------------
// 场景顶点着色器：把顶点属性原样传给片元着色器，并做视图 / 投影变换。
// 顶点格式（12 个 float）：
//   location 0 : aPos    位置
//   location 1 : aNormal 法线
//   location 2 : aUv     贴图坐标
//   location 3 : aMeta   (材质编号, 环境光遮蔽, 所在处地面高度, 附加数据)
// ----------------------------------------------------------------------------
layout (location = 0) in vec3 aPos;
layout (location = 1) in vec3 aNormal;
layout (location = 2) in vec2 aUv;
layout (location = 3) in vec4 aMeta;

uniform mat4 uView;
uniform mat4 uProj;

out vec3  vWorldPos;
out vec3  vNormal;
out vec2  vUv;
flat out float vMat;
out float vAo;
out float vFloorY;
flat out float vExtra;

void main()
{
    vWorldPos = aPos;
    vNormal   = aNormal;
    vUv       = aUv;
    vMat      = aMeta.x;
    vAo       = aMeta.y;
    vFloorY   = aMeta.z;
    vExtra    = aMeta.w;

    gl_Position = uProj * uView * vec4(aPos, 1.0);
}
