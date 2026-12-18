#pragma once
// Ray traced sun shadows for the static scenery, based on the CG9 ray tracer
// (Raytracer::shade -> shadow ray from the hit point towards the light, Object::anyIntersection).
//
// CG9 tests every object for every ray (fine for a few spheres). Here the scene has ~5000 boxes
// (trees, grandstands, pit building, gantry, boards, barrier posts), so the boxes are put into a
// 2D uniform grid and a shadow ray only tests the boxes in the cells it passes over.
// The result is a shadow map (lightmap) over the whole terrain: 1 = sun visible, 0 = in shadow.
// The terrain and track shaders sample it; the moving cars are ray traced per pixel in the shaders.

#include <glm/glm.hpp>
#include <vector>
#include <cmath>
#include <algorithm>

struct OBB                      // oriented box: centre, unit axes, half sizes
{
	glm::vec3 c;
	glm::vec3 axis[3];
	glm::vec3 half;
};

// ray / oriented box (slab test). True if the box is hit for 0 < t < tMax.
inline bool RayHitsOBB(const OBB& b, const glm::vec3& o, const glm::vec3& d, float tMax)
{
	glm::vec3 p = b.c - o;
	float tn = 0.0f, tf = tMax;
	for (int i = 0; i < 3; i++)
	{
		float e = glm::dot(b.axis[i], p);
		float f = glm::dot(b.axis[i], d);
		float h = b.half[i];
		if (std::fabs(f) > 1e-7f)
		{
			float t1 = (e + h) / f, t2 = (e - h) / f;
			if (t1 > t2) std::swap(t1, t2);
			tn = std::max(tn, t1);
			tf = std::min(tf, t2);
			if (tn > tf) return false;
		}
		else if (-e - h > 0.0f || -e + h < 0.0f)
			return false;   // parallel and outside the slab
	}
	return true;
}

class ShadowBaker
{
public:
	// minX/minZ/size: square area of the lightmap, res: texels per side
	void Build(const std::vector<OBB>& boxes, float minX, float minZ, float size, float cell = 16.0f)
	{
		mBoxes = &boxes;
		mMinX = minX; mMinZ = minZ; mCell = cell;
		mN = (int)std::ceil(size / cell) + 1;
		mGrid.assign(mN * mN, std::vector<int>());
		mMaxTop = 0.0f;
		for (int i = 0; i < (int)boxes.size(); i++)
		{
			const OBB& b = boxes[i];
			// world AABB of the box
			glm::vec3 ext(0.0f);
			for (int a = 0; a < 3; a++)
				ext += glm::abs(b.axis[a]) * b.half[a];
			mMaxTop = std::max(mMaxTop, b.c.y + ext.y);
			int x0 = CellX(b.c.x - ext.x), x1 = CellX(b.c.x + ext.x);
			int z0 = CellZ(b.c.z - ext.z), z1 = CellZ(b.c.z + ext.z);
			for (int z = z0; z <= z1; z++)
				for (int x = x0; x <= x1; x++)
					mGrid[z * mN + x].push_back(i);
		}
	}

	// CG9 shadow ray: does anything block the way from p towards the sun?
	bool InShadow(const glm::vec3& p, const glm::vec3& sunDir) const
	{
		// the ray only needs to go until it is above the highest object
		float tMax = (mMaxTop - p.y) / std::max(sunDir.y, 0.05f);
		if (tMax <= 0.0f) return false;
		float horiz = tMax * std::sqrt(sunDir.x * sunDir.x + sunDir.z * sunDir.z);
		int steps = (int)(horiz / (mCell * 0.5f)) + 2;
		int lastCell = -1;
		for (int s = 0; s <= steps; s++)
		{
			float t = tMax * s / steps;
			int cx = CellX(p.x + sunDir.x * t), cz = CellZ(p.z + sunDir.z * t);
			int id = cz * mN + cx;
			if (id == lastCell) continue;
			lastCell = id;
			for (int bi : mGrid[id])
				if (RayHitsOBB((*mBoxes)[bi], p, sunDir, tMax))
					return true;
		}
		return false;
	}

	// lightmap: heightAt(x, z) gives the ground height, the result is res*res bytes (255 = sunlit)
	template <class HeightFn>
	std::vector<unsigned char> BakeLightmap(int res, float size, const glm::vec3& sunDir, HeightFn heightAt)
	{
		std::vector<float> lit(res * res);
		for (int y = 0; y < res; y++)
			for (int x = 0; x < res; x++)
			{
				float wx = mMinX + (x + 0.5f) / res * size;
				float wz = mMinZ + (y + 0.5f) / res * size;
				glm::vec3 p(wx, heightAt(wx, wz) + 0.3f, wz);
				lit[y * res + x] = InShadow(p, sunDir) ? 0.0f : 1.0f;
			}
		// soften the edges a little (the sun is a disc, not a point): two 3x3 box blurs
		for (int pass = 0; pass < 2; pass++)
		{
			std::vector<float> tmp(lit.size());
			for (int y = 0; y < res; y++)
				for (int x = 0; x < res; x++)
				{
					float s = 0.0f;
					int n = 0;
					for (int dy = -1; dy <= 1; dy++)
						for (int dx = -1; dx <= 1; dx++)
						{
							int xx = x + dx, yy = y + dy;
							if (xx < 0 || yy < 0 || xx >= res || yy >= res) continue;
							s += lit[yy * res + xx];
							n++;
						}
					tmp[y * res + x] = s / n;
				}
			lit.swap(tmp);
		}
		std::vector<unsigned char> out(res * res);
		for (size_t i = 0; i < lit.size(); i++)
			out[i] = (unsigned char)(lit[i] * 255.0f + 0.5f);
		return out;
	}

private:
	const std::vector<OBB>* mBoxes = nullptr;
	std::vector<std::vector<int>> mGrid;
	float mMinX = 0, mMinZ = 0, mCell = 16.0f, mMaxTop = 0;
	int mN = 1;
	int CellX(float x) const { return std::min(std::max((int)((x - mMinX) / mCell), 0), mN - 1); }
	int CellZ(float z) const { return std::min(std::max((int)((z - mMinZ) / mCell), 0), mN - 1); }
};
