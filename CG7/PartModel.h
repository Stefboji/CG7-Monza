#pragma once
// Assimp model loader (based on the CG5.2/CG6 Model.h) that keeps every object / material of
// the file as a separate part: the F1 car body gets a colour per Blender object, the SC20 wheel
// keeps its .mtl colours and diffuse textures, and parts can be animated separately
// (wheel spins, brake caliper stays, DRS flap opens).
// Vertex layout matches object.vert: 0 = position, 1 = normal, 2 = colour (constant), 3 = uv.

#include <GL/glew.h>
#include <glm/glm.hpp>

#include <assimp/Importer.hpp>
#include <assimp/scene.h>
#include <assimp/postprocess.h>

#include <string>
#include <vector>
#include <map>
#include <cstdio>

#include "Shader.h"
#include "stb_image.h"

struct ModelPart
{
	std::string name;        // object (node) name
	std::string material;    // material name from the .mtl
	GLuint vao = 0, vbo = 0, ebo = 0;
	GLsizei count = 0;
	glm::vec3 color = glm::vec3(0.8f);
	GLuint texture = 0;      // diffuse texture (0 = use colour)
	float ks = 0.5f;
	float shininess = 32.0f;
	bool spins = true;       // wheel parts: false for the brake caliper
	glm::vec3 bbMin = glm::vec3(1e30f), bbMax = glm::vec3(-1e30f);
};

class PartModel
{
public:
	std::vector<ModelPart> parts;
	glm::vec3 bbMin = glm::vec3(1e30f), bbMax = glm::vec3(-1e30f);

	bool Load(const std::string& path)
	{
		Assimp::Importer importer;
		const aiScene* scene = importer.ReadFile(path,
			aiProcess_Triangulate | aiProcess_GenSmoothNormals | aiProcess_JoinIdenticalVertices);
		if (!scene || !scene->mRootNode)
		{
			printf("ERROR::ASSIMP::%s\n", importer.GetErrorString());
			return false;
		}
		directory = path.substr(0, path.find_last_of("/\\"));
		ProcessNode(scene->mRootNode, scene, aiMatrix4x4());
		size_t tris = 0;
		for (auto& p : parts) tris += p.count / 3;
		printf("Loaded %s: %zu parts, %zu triangles\n", path.c_str(), parts.size(), tris);
		return !parts.empty();
	}

	// draw the parts with the object shader ("model" must already be set).
	// which: 0 = all, 1 = only spinning parts, 2 = only static parts
	void Draw(Shader& shader, int which = 0) const
	{
		for (const auto& p : parts)
		{
			if (which == 1 && !p.spins) continue;
			if (which == 2 && p.spins) continue;
			DrawPart(shader, p);
		}
		shader.setBool("useTexture", false);
		glBindVertexArray(0);
	}

	static void DrawPart(Shader& shader, const ModelPart& p)
	{
		shader.setFloat("ks", p.ks);
		shader.setFloat("shininess", p.shininess);
		if (p.texture)
		{
			shader.setBool("useTexture", true);
			glActiveTexture(GL_TEXTURE2);
			glBindTexture(GL_TEXTURE_2D, p.texture);
		}
		else
			shader.setBool("useTexture", false);
		glVertexAttrib3f(2, p.color.r, p.color.g, p.color.b);
		glBindVertexArray(p.vao);
		glDrawElements(GL_TRIANGLES, p.count, GL_UNSIGNED_INT, 0);
	}

	ModelPart* Find(const std::string& name)
	{
		for (auto& p : parts)
			if (p.name == name) return &p;
		return nullptr;
	}

	void Release()
	{
		for (auto& p : parts)
		{
			glDeleteVertexArrays(1, &p.vao);
			glDeleteBuffers(1, &p.vbo);
			glDeleteBuffers(1, &p.ebo);
		}
		for (auto& t : textureCache)
			glDeleteTextures(1, &t.second);
		parts.clear();
		textureCache.clear();
	}

private:
	std::string directory;
	std::map<std::string, GLuint> textureCache;

	GLuint LoadTextureFile(const std::string& file)
	{
		auto it = textureCache.find(file);
		if (it != textureCache.end()) return it->second;
		std::string full = directory + "/" + file;
		int w, h, ch;
		stbi_set_flip_vertically_on_load(true);
		unsigned char* data = stbi_load(full.c_str(), &w, &h, &ch, 3);
		GLuint id = 0;
		if (data)
		{
			glGenTextures(1, &id);
			glBindTexture(GL_TEXTURE_2D, id);
			glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
			glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, w, h, 0, GL_RGB, GL_UNSIGNED_BYTE, data);
			glGenerateMipmap(GL_TEXTURE_2D);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
			glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
			stbi_image_free(data);
			printf("  texture %s (%dx%d)\n", file.c_str(), w, h);
		}
		else
			printf("  texture %s not found - using the material colour\n", file.c_str());
		textureCache[file] = id;
		return id;
	}

	void ProcessNode(aiNode* node, const aiScene* scene, const aiMatrix4x4& parent)
	{
		aiMatrix4x4 m = parent * node->mTransformation;
		for (unsigned int i = 0; i < node->mNumMeshes; i++)
		{
			aiMesh* mesh = scene->mMeshes[node->mMeshes[i]];
			std::string name = node->mName.C_Str();
			if (name.empty() || name == "defaultobject") name = mesh->mName.C_Str();
			AddMesh(mesh, scene, name, m);
		}
		for (unsigned int i = 0; i < node->mNumChildren; i++)
			ProcessNode(node->mChildren[i], scene, m);
	}

	void AddMesh(aiMesh* mesh, const aiScene* scene, const std::string& name, const aiMatrix4x4& m)
	{
		ModelPart part;
		part.name = name;

		// material: name, diffuse colour, diffuse texture
		if (mesh->mMaterialIndex < scene->mNumMaterials)
		{
			aiMaterial* mat = scene->mMaterials[mesh->mMaterialIndex];
			aiString s;
			if (mat->Get(AI_MATKEY_NAME, s) == AI_SUCCESS) part.material = s.C_Str();
			aiColor3D kd(0.8f, 0.8f, 0.8f);
			if (mat->Get(AI_MATKEY_COLOR_DIFFUSE, kd) == AI_SUCCESS) part.color = glm::vec3(kd.r, kd.g, kd.b);
			aiString tex;
			if (mat->GetTextureCount(aiTextureType_DIFFUSE) > 0 &&
				mat->GetTexture(aiTextureType_DIFFUSE, 0, &tex) == AI_SUCCESS && tex.length > 0 &&
				mesh->HasTextureCoords(0))
				part.texture = LoadTextureFile(tex.C_Str());
		}

		aiMatrix3x3 nm(m);
		nm.Inverse().Transpose();
		std::vector<float> v;
		v.reserve(mesh->mNumVertices * 8);
		for (unsigned int i = 0; i < mesh->mNumVertices; i++)
		{
			aiVector3D p = m * mesh->mVertices[i];
			aiVector3D n = mesh->HasNormals() ? nm * mesh->mNormals[i] : aiVector3D(0, 1, 0);
			n.Normalize();
			aiVector3D uv = mesh->HasTextureCoords(0) ? mesh->mTextureCoords[0][i] : aiVector3D(0, 0, 0);
			v.insert(v.end(), { p.x, p.y, p.z, n.x, n.y, n.z, uv.x, uv.y });
			glm::vec3 gp(p.x, p.y, p.z);
			part.bbMin = glm::min(part.bbMin, gp);
			part.bbMax = glm::max(part.bbMax, gp);
		}
		bbMin = glm::min(bbMin, part.bbMin);
		bbMax = glm::max(bbMax, part.bbMax);

		std::vector<unsigned int> idx;
		idx.reserve(mesh->mNumFaces * 3);
		for (unsigned int f = 0; f < mesh->mNumFaces; f++)
			if (mesh->mFaces[f].mNumIndices == 3)
				idx.insert(idx.end(), { mesh->mFaces[f].mIndices[0], mesh->mFaces[f].mIndices[1], mesh->mFaces[f].mIndices[2] });

		part.count = (GLsizei)idx.size();
		glGenVertexArrays(1, &part.vao);
		glGenBuffers(1, &part.vbo);
		glGenBuffers(1, &part.ebo);
		glBindVertexArray(part.vao);
		glBindBuffer(GL_ARRAY_BUFFER, part.vbo);
		glBufferData(GL_ARRAY_BUFFER, v.size() * sizeof(float), v.data(), GL_STATIC_DRAW);
		glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, part.ebo);
		glBufferData(GL_ELEMENT_ARRAY_BUFFER, idx.size() * sizeof(unsigned int), idx.data(), GL_STATIC_DRAW);
		glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (void*)0);
		glEnableVertexAttribArray(0);
		glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (void*)(3 * sizeof(float)));
		glEnableVertexAttribArray(1);
		glDisableVertexAttribArray(2);   // colour from glVertexAttrib3f
		glVertexAttribPointer(3, 2, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (void*)(6 * sizeof(float)));
		glEnableVertexAttribArray(3);
		glBindVertexArray(0);
		parts.push_back(part);
	}
};
